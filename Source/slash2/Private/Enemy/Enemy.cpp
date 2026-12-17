
#include "Enemy/Enemy.h"
#include "AIController.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/AttributeComponent.h"
#include "Components/WidgetComponent.h"
#include "Perception/PawnSensingComponent.h"
#include "HUD/HealthBarComponent.h"
#include "Items/Weapons/Weapon.h"
#include "Items/Souls.h"

namespace
{
	/* 计算追击时的移动到达半径：
	   引擎判定“到达”时会把敌人和目标的胶囊半径一起算进去
	   （PathFollowingComponent::HasReachedDestination：
	    AcceptanceRadius + GoalRadius + AgentRadius*1.1），
	   所以体型大的敌人（如 Raptor：胶囊半径 126）即使 AttackRadius = 300，
	   用 AcceptanceRadius = 250 也会停在约 420 处，永远进不了攻击范围。
	   这里按攻击半径反推上限：停步距离最多到 AttackRadius 的 80%，
	   剩下 20% 留给高度差和目标移动。 */
	double ComputeChaseAcceptanceRadius(const AEnemy& Enemy, const AActor* Target, double InAttackRadius, double AcceptanceRadius)
	{
		if (Target == nullptr) return AcceptanceRadius;

		const double AgentRadius = Enemy.GetSimpleCollisionRadius();
		const double GoalRadius = Target->GetSimpleCollisionRadius();
		const double ReachPadding = AgentRadius * 1.1 + GoalRadius; // 与引擎 HasReachedDestination 的附加量一致
		const double MaxAcceptance = InAttackRadius * 0.8 - ReachPadding;

		return FMath::Clamp(FMath::Min(AcceptanceRadius, MaxAcceptance), 0.0, AcceptanceRadius);
	}
}

AEnemy::AEnemy()
{
	PrimaryActorTick.bCanEverTick = true;

	GetMesh()->SetCollisionObjectType(ECollisionChannel::ECC_WorldDynamic);//将碰撞预设改为WorldDynamic
	GetMesh()->SetCollisionResponseToChannel(ECollisionChannel::ECC_Visibility, ECollisionResponse::ECR_Block);//将网格体Visibilty(可视通道)的碰撞响应改为Block
	GetMesh()->SetCollisionResponseToChannel(ECollisionChannel::ECC_Camera, ECollisionResponse::ECR_Ignore);//将网格体的Camera(相机)的碰撞相应改为Ignore
	GetMesh()->SetGenerateOverlapEvents(true);//开启生成重叠事件
	

	

    HealthBarWidget = CreateDefaultSubobject<UHealthBarComponent>(TEXT("HealthBar"));//创建一个健康hud组件
    HealthBarWidget->SetupAttachment(GetRootComponent());
	GetCharacterMovement()->bOrientRotationToMovement = true;//角色的移动方向与加速方向或朝向一致
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;//关闭角色的Y轴旋转
	bUseControllerRotationRoll = false;


	PawnSensing = CreateDefaultSubobject<UPawnSensingComponent>(TEXT("PawnSensingComponent"));//创建一个感知组件
	PawnSensing->SightRadius = 9000.f;//感知距离
    PawnSensing->SetPeripheralVisionAngle(45.f);//感知角度
}

void AEnemy::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);


	if (IsDead())return;
	if (bHitReacting) return;// 受击硬直中:不评估 AI,等受击动画播完再行动
	if (EnemyState > EEnemyState::EES_Patrolling)//敌人状态大于EES_Patrolling
	{
		//检测战斗目标
		CheckCombatTarget();
	}
	else
	{
		//检测巡逻目标
		CheckPatrolTarget();
	}
}

float AEnemy::TakeDamage(float DamageAmount, const FDamageEvent& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	HandleDamage(DamageAmount);
	CombatTarget = EventInstigator->GetPawn();//获取对Enemy造成伤害的Pawn赋给CombatTarget，便于Enemy对该pawn进行动作
	if (IsInsideAttackRadius())
	{
		EnemyState = EEnemyState::EES_Attacking;
		UE_LOG(LogTemp, Warning, TEXT("Enemy Attacking"));
	}
	else if (IsOutsideAttackRadius())
	{
		ChaseTarget();
	}

	return DamageAmount;
}

void AEnemy::Destroyed()
{
	//在游戏过程中或在编辑器中被明确销毁时调用，而不是在关卡流或游戏结束时调用。
	if (EquippedWeapon)
	{
		EquippedWeapon->Destroy();
	}
}

void AEnemy::GetHit_Implementation(const FVector& ImpactPoint, AActor* Hitter)
{

	if(!IsDead()) ShowHealthBar();
	Super::GetHit_Implementation(ImpactPoint,Hitter);
	// 存活时基类 GetHit 已播放过受击动画, 这里只处理死亡, 不再重复调用 DirectionalHitReact
	if (!IsAlive())
	{
		Die(ImpactPoint,Hitter);
	}
	ClearPatrolTimer();
	ClearAttackTimer();
	SetWeaponCollisionEnabled(ECollisionEnabled::NoCollision);
	StopAttackMontage();
	

	if (IsAlive())
	{
		/* 受击硬直与受击动画时长解耦: 受击后统一进入 HitStunMin~HitStunMax 的硬直,
		   不依赖受击动画是否在播; 到点由 OnHitReactStunFinished 收掉动画并恢复 AI */
		bHitReacting = true;
		if (EnemyController) EnemyController->StopMovement();

		// 复用 AttackTimer 句柄: 硬直期间它挂的是硬直回调, 不会触发 Attack;
		// 到点后 CheckCombatTarget()->StartAttackTimer() 再把它重设为攻击计时器
		const float HitStunTime = FMath::RandRange(HitStunMin, HitStunMax);
		GetWorldTimerManager().SetTimer(AttackTimer, this, &AEnemy::OnHitReactStunFinished, HitStunTime);
	}
}

/* 受击动画播放结束回调(由 AnimInstance 的 OnMontageEnded 委托触发)
   硬直时长只由 HitStunMin~HitStunMax 计时器决定, 受击动画自然播完不会提前解除硬直;
   本回调只在硬直计时器意外丢失时兜底解除硬直, 防止 bHitReacting 卡死 */
void AEnemy::OnHitReactMontageEnded(UAnimMontage* Montage, bool bInterrupted)
{
	if (Montage != GetHitReactMontage()) return;// 只处理受击蒙太奇,忽略攻击/死亡等其他蒙太奇

	if (bInterrupted)
	{
		/* 受击动画被中断: 可能是连击时新的受击动画正在播放,
		   也可能是硬直到点主动停止, 都保持当前硬直/计时状态不处理 */
		return;
	}
	if (!IsAlive()) return;// 已死亡则不恢复

	/* 受击动画完整播完但硬直已先结束(硬直到点/已重新开始攻击计时):
	   不要重置状态或清 AttackTimer, 否则会把刚排上的攻击计时器清掉重排 */
	if (!bHitReacting) return;

	/* 受击动画比硬直计时短(动画自然播完但硬直还没到点): 继续等计时器到点,
	   硬直时长不被动画结束提前 */
	if (GetWorldTimerManager().IsTimerActive(AttackTimer)) return;

	/* 兜底: 硬直计时器意外丢失时, 受击动画已播完就直接解除硬直并恢复状态机 */
	bHitReacting = false;
	EnemyState = EEnemyState::EES_NoState;
	CheckCombatTarget();
}

/* 受击硬直计时结束(由 AttackTimer 触发):
   解除硬直, 提前收掉还没播完的受击动画, 再按当前战斗位置恢复 AI;
   仍在攻击范围内会经 CheckCombatTarget()->CanAttack() 重新 StartAttackTimer */
void AEnemy::OnHitReactStunFinished()
{
	bHitReacting = false;
	EnemyState = EEnemyState::EES_NoState;

	// 受击动画(约 1.0/1.43 秒)通常长于硬直(0.3~0.5 秒): 到点主动停止, 不让硬直被动画拖长;
	// Montage_Stop 走中断分支, 触发的 OnHitReactMontageEnded 会带 bInterrupted=true 直接返回
	if (UAnimInstance* AnimInstance = GetMesh()->GetAnimInstance())
	{
		if (GetHitReactMontage() && AnimInstance->Montage_IsPlaying(GetHitReactMontage()))
		{
			AnimInstance->Montage_Stop(HitReactBlendOutTime, GetHitReactMontage());
		}
	}

	CheckCombatTarget();// 攻击范围内 → StartAttackTimer(); 否则 → ChaseTarget()/StartPatrolling()
}

void AEnemy::BeginPlay()
{
	Super::BeginPlay();

	if (PawnSensing)
	{
		PawnSensing->OnSeePawn.AddDynamic(this, &AEnemy::PawnSeen);//当敌人被感知时，调用PawnSeen
	}
	InitializeEnemy();
	Tags.Add(FName("Enemy"));

	/* 绑定受击动画结束回调:受击动画播完后解除硬直、恢复 AI(见 OnHitReactMontageEnded) */
	if (UAnimInstance* AnimInstance = GetMesh()->GetAnimInstance())
	{
		AnimInstance->OnMontageEnded.AddDynamic(this, &AEnemy::OnHitReactMontageEnded);
	}
}

void AEnemy::Die(const FVector& ImpactPoint, AActor* Hitter)
{
	EnemyState = EEnemyState::EES_Dead;//设置状态为死亡
	Super::Die(ImpactPoint,Hitter);
	ClearAttackTimer();
	HideHealthBar();
	DisableCapsule();
	SetLifeSpan(DeathLifeSpan);//敌人在死亡三秒后销毁
	GetCharacterMovement()->bOrientRotationToMovement = false;
	SpawnSoul();
}

void AEnemy::SpawnSoul()
{
	UWorld* World = GetWorld();
	if (World && SoulClass && Attributes)
	{
		const FVector SpawnLocation = GetActorLocation();//掉落灵魂位置在敌人尸体上面

		ASouls* SpawnedSoul = World->SpawnActor<ASouls>(SoulClass, SpawnLocation, GetActorRotation());//如果敌人死亡掉落灵魂
		if (SpawnedSoul)
		{
			SpawnedSoul->SetSouls(Attributes->GetSouls());//设置敌人的灵魂数量
		}
	}
}

void AEnemy::Attack()
{
	Super::Attack();
	if(CombatTarget == nullptr) return;//敌人没有目标,则返回
	EnemyState = EEnemyState::EES_Engaged;//设置状态为战斗
	PlayAttackMontage();

}

bool AEnemy::CanAttack()
{
	bool CanAttack =
		IsInsideAttackRadius()
		&& !IsAttacking()
		&& !IsEngaged()
		&& !IsDead()
		&& !(CombatTarget && CombatTarget->ActorHasTag(FName("Dead")));// 保险:目标已死亡则不再攻击
	return CanAttack;
}

void AEnemy::AttackEnd()
{
	EnemyState = EEnemyState::EES_NoState;//设置状态为无状态

	CheckCombatTarget();//检测战斗目标
}

void AEnemy::HandleDamage(float DamageAmount)
{
	Super::HandleDamage(DamageAmount);
	if (Attributes && HealthBarWidget)
	{
		HealthBarWidget->SetHealthPercent(Attributes->GetHealthPercent());//通过Weapon的Damage的伤害更新健康hud
	}

}

void AEnemy::InitializeEnemy()
{
	EnemyController = Cast<AAIController>(GetController());//将敌人的控制器保存在EnemyController中
	HideHealthBar();
	MoveToTarget(PatrolTarget);//移动到目标点
	SpawnDefultWeapon();
}

void AEnemy::CheckPatrolTarget()
{
	if (InTargetRange(PatrolTarget, PatrolRadius))
	{
		PatrolTarget = ChoosePatrolTarget();//随机选择一个巡逻目标点
		const float WaitTime = FMath::RandRange(PatrolWaitMin, PatrolWaitMax);
		GetWorldTimerManager().SetTimer(PatrolTimer, this, &AEnemy::PatrolTimerFinished, WaitTime);//创建一个计时器，计时结束后调用PatrolTimerFinished
	}
}

void AEnemy::CheckCombatTarget()
{
	// 目标已死亡:立刻脱战,回去做自己的事(覆盖追击与攻击两条路径)
	if (CombatTarget && CombatTarget->ActorHasTag(FName("Dead")))
	{
		ClearAttackTimer();
		LostInterest();//CombatTarget置空并隐藏血条;之后IsOutsideCombatRadius()会返回true,自然转入巡逻
		if (!IsEngaged())//正在挥砍时不打断,交给AttackEnd收尾
		{
			StartPatrolling();
		}
		return;
	}
	if (IsOutsideCombatRadius())//如果Enemy距离CombatTarget大于检测半径，也就是目标在战斗检测范围外
	{
		ClearAttackTimer();
		LostInterest();//失去兴趣函数
		if (!IsEngaged())
		{
			//如果不在交战，则开始巡逻
			StartPatrolling();//开始巡逻
		}
	}
	/* 只有“不在攻击范围 && 没在追击 && 也没进入攻击流程”时才追击。
	   一旦攻击已经触发（等待出手 EES_Attacking 或正在挥砍 EES_Engaged），即使目标跑出攻击半径，
	   也让这一刀挥完，不要再清掉攻击计时器；手感与 Paladin 一致 */
	else if (IsOutsideAttackRadius() && !IsChasing() && !IsAttacking() && !IsEngaged())
	{
		ClearAttackTimer();
		ChaseTarget();//追击主角
	}
	else if (CanAttack())
	{
		ClearAttackTimer();
		StartAttackTimer();//设置攻击间隔
	}

}

void AEnemy::PatrolTimerFinished()
{
	//当轮询时间结束时，开始移动
	MoveToTarget(PatrolTarget);
}

void AEnemy::HideHealthBar()
{
	if (HealthBarWidget)
	{
		HealthBarWidget->SetVisibility(false);//如果有Enemy血条，则隐藏
	}
}

void AEnemy::ShowHealthBar()
{
	if (HealthBarWidget)
	{
		HealthBarWidget->SetVisibility(true);//如果有Enemy血条，则显示
	}
}

void AEnemy::LostInterest()
{
	CombatTarget = nullptr;//重置CombatTarget,使Enemy血条再次消失
	HideHealthBar();//隐藏血条
}

void AEnemy::StartPatrolling()
{
	EnemyState = EEnemyState::EES_Patrolling;//敌人进入巡逻状态
	GetCharacterMovement()->MaxWalkSpeed = PatrollingSpeed;//敌人移动速度改为124
	MoveToTarget(PatrolTarget);//移动到PatrolTarget
}

void AEnemy::ChaseTarget()
{
	//敌人不在攻击范围内而且没有追击目标,则追击目标
	EnemyState = EEnemyState::EES_Chasing;
	GetCharacterMovement()->MaxWalkSpeed = ChasingSpeed;

	if (EnemyController == nullptr || CombatTarget == nullptr) return;

	/* 追击专用的到达半径：确保停步时落在攻击半径以内（原因见 ComputeChaseAcceptanceRadius） */
	FAIMoveRequest MoveRequest;
	MoveRequest.SetGoalActor(CombatTarget);
	MoveRequest.SetAcceptanceRadius(ComputeChaseAcceptanceRadius(*this, CombatTarget, AttackRadius, AcceptanceRadius));
	EnemyController->MoveTo(MoveRequest);
}

bool AEnemy::IsOutsideCombatRadius()
{
	//如果Enemy距离CombatTarget大于检测半径，也就是目标在战斗检测范围外
	return !InTargetRange(CombatTarget, CombatRadius);
}

bool AEnemy::IsOutsideAttackRadius()
{
	//如果在追击范围内且不在攻击范围内
	return !InTargetRange(CombatTarget, AttackRadius);
}

bool AEnemy::IsInsideAttackRadius()
{
	//在攻击范围内
	return InTargetRange(CombatTarget, AttackRadius);
}

bool AEnemy::IsChasing()
{
	return EnemyState == EEnemyState::EES_Chasing;
}

bool AEnemy::IsAttacking()
{
	//正在攻击
	return EnemyState == EEnemyState::EES_Attacking;
}

bool AEnemy::IsDead()
{
	//检查是否死亡
	return EnemyState == EEnemyState::EES_Dead;
}

bool AEnemy::IsEngaged()
{
	//检查是否在参战
	return EnemyState == EEnemyState::EES_Engaged;
}

void AEnemy::ClearPatrolTimer()
{
	GetWorldTimerManager().ClearTimer(PatrolTimer);//如果我们现在处于追逐状态，我们不希望该计时器响起，因此我们可以清除该计时器
}

void AEnemy::StartAttackTimer()
{
	EnemyState = EEnemyState::EES_Attacking;
	const float AttackTime = FMath::RandRange(AttackMin, AttackMax);
	//设置一个定时器(AttackTimer)，在设定的时间间隔(AttackTime)调用指定的本地函数(&AEnemy::Attack)。如果这个句柄已经有一个定时器，它会替换当前的定时器。
	GetWorldTimerManager().SetTimer(AttackTimer, this, &AEnemy::Attack, AttackTime);
}

void AEnemy::ClearAttackTimer()
{
	GetWorldTimerManager().ClearTimer(AttackTimer);
}

bool AEnemy::InTargetRange(AActor* Target, double Radius)
{
	if (Target == nullptr)return false;
	const double DistanceToTarget = (Target->GetActorLocation() - GetActorLocation()).Size();//从Enemy到Target的向量。
	return DistanceToTarget <= Radius;
}

void AEnemy::MoveToTarget(AActor* Target)
{
	if (EnemyController == nullptr|| Target == nullptr)return;
	FAIMoveRequest MoveRequest;//创建一个移动请求
	MoveRequest.SetGoalActor(Target);//设置移动的目标
	MoveRequest.SetAcceptanceRadius(AcceptanceRadius);//设置移动的半径
	EnemyController->MoveTo(MoveRequest);//移动到目标
	
}

AActor* AEnemy::ChoosePatrolTarget()
{
	TArray<AActor*> ValidTargets;//这个数组用于存储剩下的PatrolTargets(除了当前跟踪的PatrolTargets)
	for (AActor* Target : PatrolTargets)
	{
		if (Target != PatrolTarget)//如果PatrolTargets不是当前正在跟踪的PatrolTarget
		{
			ValidTargets.AddUnique(Target);//将PatrolTargets添加到ValidTargets中
		}
	}

	const int32 NumPatrolTargets = ValidTargets.Num();//获取巡逻目标数量
	if (NumPatrolTargets > 0)//如果巡逻目标数量大于0
	{
		const int32 TargetSelection = FMath::RandRange(0, NumPatrolTargets - 1);//随机选择一个PatrolTargets的索引
		return ValidTargets[TargetSelection];//获取TargetSelection,赋给Target
	}

	return nullptr;
}

void AEnemy::SpawnDefultWeapon()
{
	UWorld* World = GetWorld();
	if (World && WeaponClass)
	{
		AWeapon* DefultWeapon = World->SpawnActor<AWeapon>(WeaponClass);//在世界生成一个武器给敌人
		DefultWeapon->Equip(GetMesh(), FName("WeaponSocket"), this, this);//通过函数将武器装到插槽上面
		EquippedWeapon = DefultWeapon;//设置已经装备过的武器
	}
}

void AEnemy::PawnSeen(APawn* SeenPawn)
{
	//判断是否追踪目标
	if (bHitReacting) return;// 受击硬直中不重新索敌,避免受击动画期间跑去追目标
	const bool bShouldChaseTarget =
		EnemyState != EEnemyState::EES_Dead &&
		EnemyState != EEnemyState::EES_Chasing &&
		EnemyState < EEnemyState::EES_Attacking &&
		!SeenPawn->ActorHasTag(FName("Dead")) &&// 已死亡的玩家不再是索敌目标
		SeenPawn->ActorHasTag(FName("EngageableTarget"));
	if (bShouldChaseTarget)
	{
		CombatTarget = SeenPawn;//战斗目标为SeenPawn所看到的玩家
		ShowHealthBar();// 只有存活且真正要追击时才显示血条,死亡后不再显示
		ClearPatrolTimer();
		ChaseTarget();
	}
	
}


