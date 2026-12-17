# SlashGameProject

一个基于 **Unreal Engine 5.0** 的第三人称 ARPG 动作游戏原型（C++ + 蓝图混合开发）。

包含近战连击、装备/收刀、方向性受击反馈、四方向死亡动画、Chaos 破碎、战利品与灵魂拾取、
靠近显示 `E` 键的交互提示、治疗拾取物与武器拾取、敌人 AI 巡逻-追击-攻击状态机以及 HUD 血条等完整战斗循环。

> ⚠️ **本仓库只包含项目自有的核心内容**。第三方素材库（AncientContent、Megascans 贴图、
> 植被包等）体积达 30 GB 且受各自许可协议约束，未纳入版本管理。
> **完整还原所需素材清单见 [ASSETS_REQUIRED.md](ASSETS_REQUIRED.md)。**

---

## 操作方式

| 按键 | 功能 |
|---|---|
| `W` `A` `S` `D` | 移动 |
| 鼠标 | 视角旋转 |
| `Space` | 跳跃 |
| `E` | 靠近拾取物 / 武器时交互拾取；否则装备 / 收起武器 |
| `鼠标左键` | 攻击（武器已装备时） |
| `Shift` | 闪避翻滚 |

按键绑定见 `Config/DefaultInput.ini`。

---

## 核心系统

### 角色与战斗

| 类 | 说明 |
|---|---|
| `ABaseCharacter` | 战斗基类。实现 `IHitInterface`，负责生命值、伤害结算、蒙太奇驱动的攻击/死亡/受击动画、方向性受击反馈（`DirectionalHitReact`）与 MotionWarping 位移对齐（`GetTranslationWarpTarget` / `GetRotationWarpTarget`）。 |
| `ASlashCharacter` | 玩家角色。弹簧臂 + 摄像机、Groom 头发/眉毛，通过 `ECharacterState` / `EActionState` 双状态机控制装备与攻击；实现 `IPickupInterface` 处理拾取并把金币/灵魂同步到 HUD。 |
| `UAttributeComponent` | 属性组件，管理 `Health` / `MaxHealth` 与金币 `Gold` / 灵魂 `Souls`，提供 `ReceiveDamage`、`GetHealthPercent`、`IsAlive`、`AddGold` / `AddSouls` 及对应 Getter。 |
| `IHitInterface` | 命中接口（`BlueprintNativeEvent`），武器命中时回调 `GetHit`，由 C++ 与蓝图共同实现。 |

### 拾取物、武器与命中检测

- `IPickupInterface` — 拾取接口，定义 `SetOverlappingItem(AItems*)`、`AddSouls(ASouls*)` 与
  `AddGold(ATreasure*)`。拾取物只与接口交互，不再依赖具体的角色类。
- `AItems` — 拾取物基类：悬浮正弦动画、`SphereComponent` 重叠检测、Niagara 特效（`ItemEffect`）；
  重叠时通过 `IPickupInterface::SetOverlappingItem` 把自身交给拾取者。
  拾取音效与特效也下沉在这里：`SpawnPickupSound()` / `SpawnPickupSystem()`，
  分别由 `PickupSound`（`USoundBase`）与 `PickupEffect`（`UNiagaraSystem`）驱动，供各拾取物复用。
- `AWeapon` — 武器：`BoxTrace` 盒型扫掠 + `Tick` 逐帧检测双保险（修复攻击时偶发打不碎物体的问题），
  命中后按 `Damage` 结算并调用 `ExecuteGetHit` 触发 `CreateFields`（Chaos 力场）。
- `ATreasure` — 战利品：重叠时通过 `IPickupInterface::AddGold` 交付金币，播放拾取音效后销毁。
- `ASouls` — 灵魂拾取物：重叠时通过 `IPickupInterface::AddSouls` 交付灵魂，播放拾取音效与
  Niagara 特效后销毁；敌人死亡时由 `AEnemy::SpawnSoul()` 按 `SoulClass` 在尸体处掉落。

### 交互提示与治疗拾取物

不做「碰到就吃」的自动拾取，而是靠近物品后在屏幕底部显示 `E` 键提示，按键才生效。
整条链路只走接口：拾取物不认识角色类，角色也不认识拾取物类。

- `IInteractableInterface` — 交互接口：`GetInteractionPrompt(AActor* Interactor)` 返回提示文字
  （返回空文本即「不显示该物品」）、`CanInteract()` 返回**此刻是否真能交互**、
  `Interact()` 执行交互并**返回是否成功**、`OnFocused` / `OnUnfocused` 供需要高亮的物体预留。
- `IPickupReceiverInterface` — 拾取接收者接口（由 `ASlashCharacter` 实现）：
  `CanReceivePickup()` 判断能否接收（满血、已死亡时拒绝），`ReceivePickup()` 真正生效并返回是否消费。
  添加新拾取类型时，只需在 `EPickupType` 加枚举值、在角色 `ReceivePickup` 里加一个分支，拾取物侧零改动。
- `FPickupPayload` / `EPickupType` — 数据层（`Health` / `Stamina` / `Gold` / `Souls`）：
  拾取物只描述「给什么、给多少」，效果由接收方按类型自行决定。
- `UInteractionComponent` — 挂在玩家角色上的交互组件（`ScanInterval` 0.1s）：
  用 `GetOverlappingActors` 复用「物品 `Sphere` ↔ 角色」的现成重叠，
  过滤实现了 `IInteractableInterface` 且提示非空的目标，再按「此刻能否交互」分成两组：
  **能交互的那组永远优先**，组内先比 `GetInteractionPriority()`（数值大者优先），优先级相同再比距离；
  一个能交互的目标都没有时，才退而显示「生命值已满」这类说明文字。
  这条优先级让治疗药水（`AHealthPickup` 返回 100）压过武器（默认 0）：血没满时身边即使有更近的武器，
  按 `E` 也是先回血、不会误切武器；满血时药水不可交互，`E` 才落到武器上。
  `TryInteract()` 的返回值语义是「这次按键归交互系统」：交互成功才返回 `true`；
  目标不可用（如满血药水）时返回 `false`，按键回落给角色原有的拔刀 / 收刀逻辑。
- 一次扫描只做一次探测：`ScanForInteractables()` 在挑目标的同时就把提示文字与「此刻能否交互」算好，
  一起交给 `UpdatePrompt()` 显示，不再对同一个目标重复调用 `GetInteractionPrompt()` / `CanInteract()`
  （这两个函数内部都会走一次 `CanReceivePickup`，现在每 0.1s 最多只剩 2 次回调）；
  `TryInteract()` 直接复用上次扫描缓存的文案与可用状态，不再额外询问目标。
  距离比较也复用循环外取出的角色位置，避免每个候选重复取 `GetActorLocation()`。
- `UInteractionPromptWidget` — 纯 Slate 绘制的提示：白底方框 + 黑色粗体 `E` + 动作文字，
  锚定屏幕底部居中（屏幕空间 UI，尺寸恒定、天然正对镜头）；提示文字为空时整个控件 `Collapsed`。
  `ShowPrompt()` 收到空键文本时只折叠白底键帽、保留说明文字——于是「满血」能显示 `生命值已满`
  而不显示 `E`，玩家一眼看出是「现在不能拿」而不是「没有这个物品」。
- `AHealthPickup` — 治疗拾取物（`AItems` 子类，蓝图 `Content/Blueprints/Items/Pickups/BP_HealthPickup`）：
  `HealAmount` 默认 30、缓慢自转的平面图标；`Interact()` 里 `Cast<IPickupReceiverInterface>` 成功后才
  播特效/音效并 `Destroy()`，`bConsumed` 保证不会重复生效。
  提示有两态：可拾取显示 `拾取 <物品名>`，不可拾取（满血）显示 `UnavailablePromptText`（默认 `生命值已满`）；
  `拾取 ` 前缀由 `PickupTypes.h` 里的 `MakePickupPrompt()` 统一拼接（治疗物和武器共用），
  物品名来自 `Pickup Display Name`（默认 `生命药水`）——打开 `BP_HealthPickup` 的 Class Defaults，
  在 `Pickup` 分类里改它就能显示「拾取 小血瓶」等不同名字，不用动 C++。
  判定统一走 `CanBePickedUpBy()` —— 用探测载荷问接收者 `CanReceivePickup()`，拾取物自己不判断血量。
  载荷由 `MakePayload()` 统一构造、接口转换由 `GetPickupReceiver()` 统一完成，`Interact()` 只调一次
  `ReceivePickup()`（接收方内部已复核满血，失败就保留物品，不会白吃）。
  `GetInteractionPriority()` 返回 100，所以只要药水可用，就永远压过武器（见上文优先级规则）。
  `Sphere` 上设了 `SetAbsolute(false, false, true)`：蓝图把 `ItemMesh` 缩到 0.45，
  若判定球跟随缩放，180 的半径在世界里只剩 81cm，解除缩放后才真正是 2m 左右。
  它**重写了 `OnSphereOverlap` / `OnSphereEndOverlap` 且不调用基类**，
  所以不会走 `AItems` 的自动拾取、也不会污染 `OverlappingItem`（`E` 键仍可正常拔刀）。
- 角色侧：`ASlashCharacter::ReceivePickup` 的 `Health` 分支调用 `UAttributeComponent::AddHealth()`
  并 `SetHUDHealth()` 立即刷新血条（`AddHealth` 会按 `MaxHealth` 截断，不会溢出）；
  `CanReceivePickup` 满血时返回 `false`：物品仍显示说明文字，但键帽隐藏、物品不消失；
  此时按 `E` 不会被交互系统吃掉，而是继续走装备 / 收刀。
- `ASlashCharacter::EKeyPressed()` 只在最前面多了一个分支：
  `if (InteractionComponent && InteractionComponent->TryInteract()) return;`
  ——按键被交互系统接管时直接返回，没目标或目标不可用时照旧走装备 / 收刀逻辑。
  该分支刻意**不判断 `IsUnoccupied()`**：需求是「武器无论满血、战斗还是闪避都能按 `E` 拾取」，
  攻击/翻滚途中也能捡起脚边的武器与药水。
- 散布：把 `BP_HealthPickup` 直接摆到关卡里即可；测试地图 `TestMap` 在出生点周围放了 5 个。

### 武器拾取

- `AWeapon` 也实现 `IInteractableInterface`：靠近一把没被拿走的武器，屏幕底部显示 `E 拾取 <武器名>`，
  按 `E` 才装备（与满血与否、是否在战斗中一律无关）。装备后 `ItemState` 变成 `EIS_Equipped`、判定球碰撞被 `DisableSphereCollision()` 关掉，
  提示立刻消失，不会对着手里的武器反复提示。
- **武器名在蓝图里改，不用动代码**：打开 `Content/Blueprints/Items/Weapons/BP_Weapon*` 的
  Class Defaults，在 `Pickup` 分类里填 `Pickup Display Name`（默认 `武器`），
  不同武器就显示「拾取 铁剑」「拾取 长枪」等；`Unavailable Prompt Text`（默认 `无法装备`）
  是角色当前无法接收时的说明文字——此时只显示文字、不显示白底 `E` 键帽。
  ⚠️ 中文名只在蓝图里填：`Weapon.cpp` 是 GBK 文件，C++ 里写中文字面量会被当 UTF-8 解析成乱码，
  所以源码里的默认文案用了 `\uXXXX` 转义。
- 装备逻辑没有被复制或改写：武器只把 `CanReceiveWeapon()` / `ReceiveWeapon()` 交给接收者，
  角色实现里直接调用原有的 `ASlashCharacter::EquipWeapon()`；`EKeyPressed()` 里
  基于 `OverlappingItem` 的旧分支保留，交互系统命中时优先。
- 灵魂与金币**不做提示**：`ASouls` / `ATreasure` 不实现 `IInteractableInterface`，
  重叠即自动拾取，原有逻辑一行未改。

### 敌人 AI

`AEnemy` 继承 `ABaseCharacter`，使用 `UPawnSensingComponent` 感知玩家。初始状态为 `EES_Patrolling`，
每帧由 `Tick` 分发：`EES_NoState` / `EES_Patrolling` 走 `CheckPatrolTarget()`，
`EES_Chasing` 及以上走 `CheckCombatTarget()`。

```
                       ┌──────────────────┐
   ┌──────────────────►│  EES_Patrolling  │    ◄── [*] 初始状态
   │                   └────────┬─────────┘      无目标 / 目标超出 CombatRadius / 目标死亡
   │                            │  PawnSeen() 感知到可交战目标
   │                            ▼
   │                   ┌──────────────────┐
   ├──────────────────►│   EES_Chasing    │    ◄── 目标在 CombatRadius 内
   │                   └────────┬─────────┘
   │                            │  进入 AttackRadius
   │                            ▼
   │                   ┌──────────────────┐
   ├──────────────────►│  EES_Attacking   │    ◄── 目标已在 AttackRadius 内
   │                   └────────┬─────────┘
   │                            │  攻击计时器到点 → Attack()
   │                            ▼
   │                   ┌──────────────────┐
   │                   │   EES_Engaged    │
   │                   └────────┬─────────┘
   │                            │  AttackEnd()（蒙太奇播完）
   │                            ▼
   │                   ┌──────────────────┐
   └───────────────────│   EES_NoState    │
                       └────────┬─────────┘
      EES_NoState 经 CheckCombatTarget() 评估后，沿左侧总线回到上面三个状态之一

   任意存活状态：
   EES_Patrolling ──┐
   EES_Chasing    ──┤
   EES_Attacking  ──┼─► EES_Dead（终态：Tick 一进来就 return）
   EES_Engaged    ──┤
   EES_NoState    ──┘
```

- **已触发的攻击不会被「跑出 AttackRadius」取消**：`CheckCombatTarget` 的追击分支条件是
  `IsOutsideAttackRadius() && !IsChasing() && !IsAttacking() && !IsEngaged()`；等待出手（`EES_Attacking`）
  与挥砍中（`EES_Engaged`）即使目标跑出 `AttackRadius` 也会继续当前攻击，不会把攻击计时器清掉。
  脱战（目标死亡 / 超出 `CombatRadius`）分支仍被 `!IsEngaged()` 挡住，不在挥砍中途切走。
- **`EES_Engaged` 不会被中途打断**：必须等攻击蒙太奇播完、`AttackEnd()` 把状态切回 `EES_NoState` 后再重新评估。
- **追击的到达半径按攻击半径反推**：引擎 `PathFollowingComponent::HasReachedDestination` 判定到达时
  会在 `AcceptanceRadius` 之上再加 `AgentRadius*1.1 + GoalRadius`，体型大的敌人会被挡在攻击范围外
  （Raptor 胶囊半径 126，`AcceptanceRadius=250` 时会停在约 420，而 `AttackRadius` 只有 300）。
  `ChaseTarget()` 改用 `ComputeChaseAcceptanceRadius()`：`clamp(min(AcceptanceRadius, AttackRadius*0.8 - 补距), 0, AcceptanceRadius)`；
  `MoveToTarget()`（巡逻）仍直接使用 `AcceptanceRadius`。
- `EES_NoState` 只是过渡态：`AttackEnd()` 会立刻调用 `CheckCombatTarget()` 重新决定去向。
- `EES_Dead` 是终态，`Tick` 一开始就 `return`，不再评估任何 AI。
- 巡逻半径内的随机点导航（`PatrolTimer` 定时切换），进入 `CombatRadius` 追击、`AttackRadius` 攻击。
- 头顶血条通过 `UHealthBarComponent` 按需显示/隐藏。
- **受击硬直由独立计时器驱动**：受击后进入 `HitStunMin`~`HitStunMax`（默认 0.3~0.5s）的硬直
  （`bHitReacting`），期间挂起 Tick 与 AI 逻辑并停止移动；计时复用 `AttackTimer` 句柄，硬直期间不会触发攻击。
  到点由 `OnHitReactStunFinished()` 解除硬直，再按 `HitReactBlendOutTime`（默认 0.2s）混合收掉
  尚未播完的受击动画，最后经 `CheckCombatTarget()` 恢复攻击 / 追击 / 巡逻。
  受击动画比硬直长不会拖长硬直，比硬直短也不会提前解除；`OnHitReactMontageEnded` 只在硬直计时器
  意外丢失时兜底解除硬直。
- **受击方向只在基类计算一次**：`ABaseCharacter::GetHit_Implementation` 用攻击者根位置
  （`Hitter->GetActorLocation()`）调用 `DirectionalHitReact`；`AEnemy::GetHit_Implementation`
  不再用受击点重复调用，只处理 `!IsAlive()` 的死亡分支，避免同一次受击播放两次受击动画。
- 死亡时按受击方向选择 `EDeathPose`（前/后/左/右），`SpawnSoul()` 掉落灵魂，
  `DeathLifeSpan` 秒后销毁。
- **玩家死亡后自动脱战**：`CheckCombatTarget` 检测到目标带 `Dead` 标签时，立即清空攻击计时器、
  `LostInterest()` 清空目标并隐藏血条、`StartPatrolling()` 回到巡逻（覆盖追击与攻击两条路径）；
  `PawnSeen` 索敌时同样排除已死亡目标，避免敌人回巡逻后被尸体反复拉回战斗。

### 死亡系统

`ABaseCharacter::Die(const FVector& ImpactPoint, AActor* Hitter)` 用点积/叉积算出受击方向，
**方向取攻击者 `Hitter` 的位置**（而非受击点，避免碰撞点偏移导致方向误判），
据此选出死亡蒙太奇 section 并写入 `DeathPose` 供动画蓝图读取；同时给角色打上 `Dead` 标签。

- `ASlashCharacter::Die` — 置 `EActionState::EAS_Dead` 锁住移动 / 跳跃 / 攻击 / 装备输入，
  关闭网格碰撞并立刻清除残余速度；重复命中不会重播死亡动画。
- `AEnemy::Die` — 关血条、禁胶囊、`SetLifeSpan(DeathLifeSpan)` 后销毁。
- 死亡蒙太奇 `AM_EchoDeath` 的四个 section 名为 **`DeathFromFront` / `DeathFromBehind` /
  `DeathFromLeft` / `DeathFromRight`**（注意带 `Death` 前缀，与受击蒙太奇不同）。
  `PlayDeathMontage` 会先用 `UAnimMontage::IsValidSectionName` 校验并输出告警——
  section 名不匹配时 `Montage_JumpToSection` 会**静默失败**，导致每次都从第一段开始播。
- 死亡姿势序列位于 `Content/Blueprints/Characters/Animations/Death/`。

### 闪避翻滚

按 `Shift` 触发闪避：`ASlashCharacter::Dodge()` 先用 `IsUnoccupied()` 判定状态，
再调用基类 `ABaseCharacter::PlayDodgeMontage()` 播放 `DodgeMontage` 的 `Default` 段，
并把 `EActionState` 切成 `EAS_Dodge`——该状态下移动 / 跳跃 / 攻击 / 装备输入全部被拒。
闪避收尾走动画通知 `DodgeEnd`：动画蓝图的 `AnimNotify_DodgeEnd` 事件调用
`ASlashCharacter::DodgeEnd()`（`UFUNCTION(BlueprintCallable)`），把状态复位成 `EAS_Unoccupied`。

- 蒙太奇 `AM_EchoDodge`：slot `DefaultSlot` + section `Default` + 名字型通知 `DodgeEnd`，
  长度 2.033s（对应 61 帧 @30fps）。
- 动画序列 `Dodge` / `Dodge_To_Idle` 位于 `Content/Blueprints/Characters/Animations/HitReact/`，
  由迁移的 Echo 素材导入后**重定向到角色骨架**（`Content/AncientContent/.../Echo_Skeleton`）。
- `DodgeEnd` 是「名字型」动画通知（`Notify` 为空，只有 `NotifyName`），运行时由
  `UAnimInstance::TriggerSingleAnimNotify` 按 `AnimNotify_<名字>` 查找 AnimInstance 上的同名函数触发；
  **该名字必须存在于角色骨架的通知名缓存里**（骨架编辑器 → Anim Notifies → Add Notify），
  否则动画蓝图的事件图里搜不到 `AnimNotify_DodgeEnd`，`DodgeEnd()` 永远不会被调用、
  角色会一直卡在 `EAS_Dodge`。

### 破碎与破坏

`ABreakableActor` 使用 `UGeometryCollectionComponent`（Chaos Destruction）实现陶罐/瓮/花瓶的碎裂，
命中后按 `TreasureClasses` 随机生成战利品并禁用胶囊碰撞。
静态几何集合资源位于 `Content/Destructibles/`。

### 动画与 HUD

- `USlashAnimInstance` — 向动画蓝图暴露 `GroundSpeed`、`IsFalling`、`CharacterState`、
  `ActionState`、`DeathPose`。
- `ASlashHUD`（继承 `AHUD`）— 在 `BeginPlay` 中按 `SlashOverlayClass` 创建 `USlashOverlay`
  并 `AddToViewport`，对应蓝图 `Content/Blueprints/HUD/BP_SlashHUD.uasset`。
- `USlashOverlay` — 玩家 HUD：生命/耐力进度条、金币与灵魂计数（`BindWidget` 绑定 `WBP_SlashOverlay`）。
- `UHealthBar` / `UHealthBarComponent` — 敌人头顶血条（绑定 `WBP_HealthBar`）。

---

## 目录结构

```
slash2.uproject                 工程文件（UE 5.0）
Config/                         引擎 / 输入 / 游戏模式配置
Source/slash2/
  Public/ · Private/
    Characters/                 角色、动画实例、死亡姿势与状态枚举
    Components/                 属性组件、交互组件
    Interfaces/                 命中、拾取、交互与拾取接收者接口
    Items/                      拾取物、武器、战利品、灵魂、治疗拾取物
    Enemy/                      敌人 AI
    Breakable/                  Chaos 破碎物
    HUD/                        ASlashHUD、血条、HUD 控件与交互提示控件
    Pawns/                      Bird Pawn
Content/
  Blueprints/                   全部蓝图（角色与动画 / 敌人 / 拾取物 / HUD / GameMode）
    Characters/Animations/      攻击 / 受击 / 闪避 / 装备 / 死亡蒙太奇，
                                Death/ 死亡姿势序列、HitReact/ 受击与闪避序列（含 Dodge / Dodge_To_Idle）
    Items/Pickups/              Treasures/ 战利品蓝图、Souls/ 灵魂蓝图、
                                BP_HealthPickup 治疗拾取物蓝图
  Map/                          关卡：NewMap（World Partition）、TestMap
  __ExternalActors__/           关卡外部 Actor（World Partition 数据，NewMap 主体内容）
  Assets/                       音效、UI 贴图、中文字体
  Effects/                      粒子、Niagara 特效与相关材质（NS_Soul / M_SoulGlow）
  Destructibles/                Chaos 几何集合（破碎物）
  Landscape/                    地形材质与图层信息
Assests/Mixamo/                 Mixamo 角色与动画的 FBX 源文件（含贴图与音效源文件）
```

> `Assests/` 为工程内既有的原目录名（拼写如此），保留原状以免影响本地流水线。

---

## 快速开始

1. 安装 **Unreal Engine 5.0**（Epic Games Launcher）。
2. 右键 `slash2.uproject` → **Generate Visual Studio project files**。
3. 用 Visual Studio 打开生成的 `slash2.sln`，以 **Development Editor** 配置编译 `slash2` 模块。
   （或直接双击 `slash2.uproject`，由引擎自动编译并打开编辑器。）
4. 打开后默认关卡为 `Content/Map/TestMap.umap`，游戏默认关卡为 `Content/Map/NewMap.umap`。

### 关于第三人称模板依赖

工程启用模块包含 `HairStrandsCore`（Groom 毛发）、`GeometryCollectionEngine`（Chaos 破碎）、
`Niagara`、`UMG`、`AIModule`，均随引擎自带，无需额外安装。

### 未包含的插件

`slash2.uproject` 中启用了本地开发工具插件 `McpAutomationBridge`，该插件用于自动化编辑流程，
**不属于游戏本体**，因此未随仓库提供。若本地没有该插件，引擎启动时会给出「插件未找到」的提示，
按提示忽略或从 `slash2.uproject` 的 `Plugins` 数组中移除该项即可，不影响工程编译与运行。

---

## 素材与编码说明

- **第三方素材未包含**：详见 [ASSETS_REQUIRED.md](ASSETS_REQUIRED.md)（含需重新导入的素材库、
  体积与使用率统计）；每个需要还原的资源包路径见 [ASSETS_MANIFEST.txt](ASSETS_MANIFEST.txt)。
- **源码编码**：部分源码文件在本地为 **GBK/CP936**（含中文注释）。
  `.gitattributes` 配置了 `working-tree-encoding`，使这些文件在版本库中以 **UTF-8** 存储，
  因此 GitHub 网页端中文注释可正常显示，同时**本地工作区文件保持原编码不变**，
  Visual Studio / MSVC 编译行为不受影响。
- **新增源码编码**：交互 / 拾取系统的新文件（`Interfaces/` 下的 `PickupTypes.h`、`PickupReceiverInterface.h`、
  `InteractableInterface.h`，以及 `InteractionComponent`、`InteractionPromptWidget`、`HealthPickup`）
  为 **UTF-8（带 BOM）**，MSVC 会按 BOM 自动识别；与上面的 GBK 文件共存不影响编译。
- **迁移素材**：`Content/Migrated/`（Echo 角色副本，含闪避动画的源数据，约 1.45 GB）同样未纳入仓库，
  其中 `Dodge` / `Dodge_To_Idle` 序列已重定向到角色骨架，详见 [ASSETS_REQUIRED.md](ASSETS_REQUIRED.md)。
- **二进制资源**：`.uasset` / `.umap` 等已在 `.gitattributes` 中标记为 `binary`，并关闭了行尾转换。

---

## 许可

本项目代码用于学习与作品展示。第三方素材（Epic Games 商城资源、Megascans、Mixamo 等）
版权归各自作者所有，未包含在本仓库中，请遵守其原始许可协议。
