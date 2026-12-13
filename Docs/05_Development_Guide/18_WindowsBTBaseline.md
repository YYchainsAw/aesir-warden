# Windows BT 基线构建与验证

本说明对应 [#8](https://github.com/YYchainsAw/AesirWarden/issues/8)。固定入口为 `/Game/Main`，目标为 Win64 Development。UE 5.8.4 CL58902052 是本次执行环境；正式验收还需基础操作、完整 BT 战斗、连续重试和目标机器记录。

## 资产与源码

先恢复具有使用许可的完整 `Content`，包括 `Main.umap`、World Partition 外部 Actor、角色动作和 UI 依赖。公开仓库有意排除这些私人/第三方资产；仅拉取 Git 和 LFS 不足以恢复第一关。构建记录应保存代码提交、未提交改动，以及本地资产清单的 SHA256。

营火的 `AS_SSH_Sit_Loop` 和 `AS_SSH_Sit_End` 由 C++ 默认软引用按需载入。首次包漏收这两个动画，导致开始游戏后回到菜单。`Config/DefaultEditor.ini` 的 `[AlwaysCookMaps]` 以完整包路径把它们加入 Cook；恢复工程仍需提供对应本地资产。

资产清单、完整日志和包保存在 `Saved` 下，不进入公开仓库。证据索引只提交版本、结果、摘要哈希和相对路径。重试修复由 [PR #33](https://github.com/YYchainsAw/AesirWarden/pull/33) 提供；验收连续重试的包必须纳入该修复并记录实际提交。

## 构建

在工程根目录用 PowerShell 执行：

```powershell
py Scripts/Project/build_windows_baseline.py --dry-run
py Scripts/Project/build_windows_baseline.py --engine 'D:/Program Files/Epic/UE_5.8'
```

脚本调用 `RunUAT.bat BuildCookRun`，构建 Editor 和 Game 目标，Cook `/Game/Main`，生成 Pak/IoStore、压缩并归档到 `Saved/Builds/WindowsBT`。可用 `--project`、`--engine`、`--map`、`--output` 显式指定恢复位置。每次执行单独保存命令、引擎版本、源码状态、退出码和日志到 `Saved/Verification/Windows/<UTC>/`。

首次构建默认完整 Cook；同一恢复工程的后续构建可加 `--iterate` 复用兼容的 Cook 数据。更换资产快照或需要排查缓存影响时重新执行完整构建。

`build_cook_run_succeeded` 仅表示 UAT 返回成功；`cold_start_verified` 仍为 false。正式启动使用包根目录的 `AesirWarden.exe`，不传 `.uproject`，不依赖 UnrealEditor 进程。

## 战斗反馈与路线提示

在项目根目录运行以下命令。将 `$Package` 指向 Windows Development 包根目录，保留可用的音频设备。报告、独立用户目录和截图位于 `Saved/Verification/WindowsRuntime/<UTC>/`。

```powershell
$Package = "Saved/Builds/WindowsBT"
py Scripts/Project/verify_windows_baseline.py --package "$Package" --only Combo
py Scripts/Project/verify_windows_baseline.py --package "$Package" --only GuardAudio
py Scripts/Project/verify_windows_baseline.py --package "$Package" --only BossHUD
py Scripts/Project/verify_windows_baseline.py --package "$Package" --only FollowWalk
```

| 用例 | 如何验证 | 范围 |
| --- | --- | --- |
| Combo | 固定 60 Hz 调用 Main 真实玩家角色的攻击、防御和闪避入口。检查 15 组连段、挥击声、实际掉血与接触声，确认玩家没有命中营火旁的 Alice | 自动放置教学对手附近的玩家。未覆盖外设输入延迟或手柄映射 |
| GuardAudio | 在胜利用例中注入格挡、精准格挡和破防三种已结算事件，检查对应音频参数 | 只验证反馈分发，实际判定窗口和听感需另外检查 |
| BossHUD | 点击开始并完整播放起身，检查同一角色留在营火和路线提示显示，临时调整玩家属性、绑定实际首领并触发破韧。等待恢复后退出 | 核对 Menu、Gameplay、VitalsAndBoss 和 PoiseBreak 四张截图。首领面板在探索场景预览 |
| FollowWalk | 跳过开场，玩家从营火步行，Alice 默认跟随。依次在楼梯顶层、洞口、教学入口等她到达 | 固定 60 Hz。测试路线只驱动玩家，逐帧检查两人的移动连续性及 Alice 的停滞时间 |

要同时验证等待和跟随指令，使用安装了服务依赖的 Python 运行以下命令。脚本启动隔离的本地服务，默认服务目录可通过 `--service-root` 指定。

```powershell
py Scripts/Companion/verify_companion_main.py --package "$Package" --mode follow
```

指令测试让玩家在 Alice 等待时先走 1.25 秒，确认她留在原地，然后发送“艾莉，跟紧我”。两种模式都要求 Alice 在每处停留点 8 秒内落地，距离玩家不超过 4 米，高度差不超过 1.2 米。离队时连续 5 秒没有进展、位置突变或漏掉停留点都会失败。失败时查看 `FOLLOW_WALK_TRACE` 中的位置、速度、寻路状态和碰撞物。

玩家首段重击从输入时的蒙太奇位置起至少保留 0.40 秒，接轻击和重击均适用。连招窗口仍在原有动画通知处打开，命中顿帧期间按动画进度计时。轻击和后续重击仍使用原配置的 0.25 秒。用间隔 0.10 秒的输入确认不会误连，用 0.20、0.30、0.40 秒确认可连。格挡或闪避应在伤害窗口结束后取代已排队的续招。

试听时依次比较挥空、实际命中、普通格挡、精准格挡、破防与破韧。玩家挥击和命中复用项目内 Alice 与首领的样本，通过音调、起播位置和音量区分。普通格挡与精准格挡共用一份样本，破防与破韧共用另一份。自动化只能确认生成了音频组件，仍需在音乐和队友同时发声时人工判断辨识度。

## 包内流程冒烟

Development 包可运行 `Aesir.Match.Smoke Victory|Defeat`。入口只在启用开发测试的非 Shipping 构建编译，普通启动不会触发测试。运行：

```powershell
py Scripts/Project/verify_windows_baseline.py --package Saved/Builds/WindowsBT
```

脚本执行包内真正的 Game 可执行文件，分别冷启动 Main，验证菜单开始、原生 Boss 入场、一次性胜败判定、结果页焦点和终局后伤害保护，并收集退出码、PASS/FAIL 标记及日志哈希。截图路径以游戏日志为准，通常位于包自身的 `Saved/Verification/MainMatch`。NPC 连接被限定到不可用的本机测试端口，子进程不继承 Bearer 凭据。

包含重试实现的集成版本可多运行一个包内用例：

```powershell
py Scripts/Project/build_windows_baseline.py --iterate --output Saved/Builds/WindowsBTRetry
py Scripts/Project/verify_windows_baseline.py --package Saved/Builds/WindowsBTRetry --only Retry
```

退出按钮用例分别启动菜单、胜利和失败三个进程：

```powershell
py Scripts/Project/verify_windows_baseline.py --package E:/AesirWardenBuilds/WindowsBTQuit-20261117 --quit
```

这三个用例调用对应 UMG 退出按钮的回调，检查引擎退出请求、无待处理地图跳转和重复结算。脚本同时核对 `UGameEngine::HandleExitCommand` 的退出来源日志及进程退出码。可用 `--only MenuQuit`、`--only VictoryQuit`、`--only DefeatQuit` 单独运行。

`BTCombat` 用例观察目标 Boss 用正常 BT 动作自然击败玩家：

```powershell
py Scripts/Project/verify_windows_baseline.py --package E:/AesirWardenBuilds/WindowsBTCombat-20261117 --only BTCombat
```

测试通过菜单开始并跳过开场，在正式开战前将原始 150 HP 的玩家放到目标 Boss 前方 180 cm。随后保持玩家被动，观察 Boss 自主决策、Montage 命中窗口、实际 GAS 伤害及自然失败。记录包含每次伤害的来源、同一 Episode 的 Action/Outcome、伤害奖励事件、终局和结果页。此用例覆盖固定位置的局部战斗，手动走关和玩家攻击胜利另行记录。

测试通过 GAS 调整生命值触发死亡，并调用原生入场入口。重试用例调用结果页按钮回调，覆盖连续重试两次、返回菜单和再次开局。真实操作走到入口、正常攻击打完整场 BT 战斗、帧率及第二台机器启动仍需单独记录。PPO 和 NPC 的最终验收分别归 #18、#22。

## 证据

保存 UAT 结果、资产清单、包文件 SHA256、运行日志与截图，并在 [BUILD-01](../06_Test_Doc/01_VerificationMatrix.md) 写明实际覆盖范围。失败时记录最先导致失败的错误和复现命令，修复后保留前后两份日志；不将尚未执行的正式检查改为通过。

2026-11-16：修复后生成 44 个文件、约 8.65 GiB 的本地包，Cook 共 2,899 个包、0 错误。Win11 / RTX 4060 Laptop GPU / D3D12 上分别冷启动胜利和失败用例，验证结果页只创建一次，重试按钮取得焦点，两次目标 Boss Episode 均记录为 `BehaviorTree`。离屏结果截图仍偏暗，界面可读性留待实机检查。构建版本、包哈希和两次运行见[证据索引](../07_Release/Evidence/WindowsBTBaseline20261116.json)。

2026-11-17 将 PR #33 和 #34 集成到本地测试分支。连续两次重试、返回菜单、再次开局和胜败回归均通过。四次开局在相同的营火坐标恢复玩家 150 HP、Boss 500 HP，分别创建独立的 BT Episode。三个旧世界的死亡委托在清理时均已解除。包版本、哈希、运行日志和截图记录在[重试证据](../07_Release/Evidence/WindowsBTRetry20261117.json)。

同日补做菜单、胜利页和失败页的退出按钮验证。三个独立游戏进程均由按钮触发 `UGameEngine::HandleExitCommand` 正常退出，退出码为 0，结算事件数和流程状态在退出请求时保持一致。原有胜败冒烟也通过回归。这份包归档到 `E:/AesirWardenBuilds/WindowsBTQuit-20261117`，其提交、包哈希和日志见[退出证据](../07_Release/Evidence/WindowsBTQuit20261117.json)。

自然 BT 战斗在同日通过 Windows 包验证。Boss 用不可防御攻击、重击和轻击共 3 次决策、4 次命中，在约 14.2 秒内造成 150 HP 实际损失。每次损失均匹配目标 Boss 的 GE Instigator 和 EffectCauser，伤害奖励事件关联到同一 Episode 的决策索引，终局为 `BossVictory`。结果页只结算一次，原有胜败冒烟回归也通过。该构建和逐击记录见[战斗证据](../07_Release/Evidence/BTCombat20261117.json)。
