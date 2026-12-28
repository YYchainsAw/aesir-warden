# Aesir Warden

一款基于 Unreal Engine 5.9 的第三人称剑盾动作游戏。玩家从营火出发，与弓手艾莉穿过守卫和断桥，在深渊下挑战双阶段的巨剑首领。项目也用于比较行为树（BT）和强化学习（RL）在同一套战斗规则下的决策表现。

**平台**　Windows 64 位　·　**入口**　`/Game/Main`　·　**配套仓库**　[Aesir AI Service](https://github.com/YYchainsAw/aesir-ai-service)

## 许可

本项目采用 [MIT + NO CLAUDE（MITNC-1.0）](LICENSE)。除第 2 条列明的排除方外，使用者可在遵守协议的前提下使用、修改、分发、再许可和销售受许可内容。

- **使用工具**　独立用户为自身目的开发、且不为 Anthropic 行事时，可自行选择工具和服务，包括 Claude。这不会授予 Anthropic 或其他排除方留存内容、用其训练或评测模型的权利。
- **分发与衍生作品**　分发副本或实质性部分时须保留版权声明、许可声明和第 2 条。衍生作品及再许可也须遵守第 2 条。

本许可仅适用于已获相应权利人授权的原创代码、脚本、测试和配置。Unreal Engine、Epic 示例、Fab 与 Paragon 素材、音效、字体、模型权重和项目文档均不在本许可范围内。分发完整游戏或素材须另行核对相应权利和许可。

## 开始游玩

拿到完整的 Windows 发行包后，将整个压缩包解压到新目录，进入 `Windows` 目录运行 `AesirWarden.exe`。保留同级的 `Engine` 和 `AesirWarden` 目录。本地 Boss 推理随完整包启动，玩家无需另装 Python。艾莉的在线对话需要网络和已授权的存档。

1. 在营火菜单选择开始游戏，进入教学区。先熟悉闪避、格挡和混合连击，再挑战使用行为树的持刀守卫。
2. 与艾莉同行，在安全区域靠近她按 **E** 交谈。过桥时注意脚下，桥边坠落会死亡。路线尽头的跳台会触发下落转场。
3. 进入首领战，观察攻击预警，利用收招间隙反击。等首领跪地并显示处决提示后按 **1**。战败后可重试，胜利后可从结尾界面返回菜单。

### 键鼠操作

| 操作 | 默认输入 |
| --- | --- |
| 移动、观察 | WASD、移动鼠标 |
| 轻击、重击、蓄力 | 鼠标左键、鼠标右键、按住右键后松开 |
| 混合连击 | 左键 → 右键 → 右键 |
| 闪避、翻滚 | 按 Shift 闪避，在衔接窗口内再按一次 Shift 翻滚 |
| 跳跃 | 空格 |
| 展开或收起战斗技巧 | P，格挡等键位以当前输入映射为准 |
| 与艾莉交谈 | 靠近按 E，Enter 发送，Esc 关闭对话 |
| 处决 | 首领跪地后按 1 |
| 暂停或继续 | 游戏中按 Esc，可进入设置、返回菜单或退出 |

## 两条 AI 链路

### 首领战

UE 负责感知、动作合法性、动画和伤害结算。BT 与 RL 共享 Boss 动作及 Gameplay Ability System（GAS）执行逻辑。冻结策略使用 `boss-sim-007` 的平衡、进攻、防守三种风格。切换策略可在同一场景下对照战斗表现。

在发行包的 `Windows` 目录打开 PowerShell，每次选择一种方式启动。

```powershell
# 默认模式，游戏托管本地 RL 进程，默认端口 8012
.\AesirWarden.exe

# 行为树基线，不启动推理进程
.\AesirWarden.exe -AesirBossPolicy=BT

# 开发联调，先在本机另行启动对应的 Boss 推理服务
.\AesirWarden.exe -AesirBossPolicy=RL -AesirBossServiceUrl=http://127.0.0.1:18012
```

托管进程从游戏初始化时开始异步启动。首次决策时若还在启动，游戏最多额外等待 2 秒。启动失败、超时或持续收到无效决策时，本场回退到 BT，下一场重新检查。详见 [Boss 启动与验证](Scripts/Boss/README.md)。

### 艾莉的对话与协同

艾莉在战斗中能远程射击、协攻和支援。对话服务处理玩家文本并返回回复、可选表情和手势建议。UE 校验并执行动作。可分别试试“跟我挥挥手吧”“你会什么技能？”和“原地等待”，观察她对寒暄、技能询问和队伍指令的不同反应。

从 v1.0.1 起，Windows 正式包在没有手动连接配置时会自动为当前 Windows 用户注册艾莉服务并绑定独立的云端存档。联网后靠近艾莉按 E 即可对话。连接失败时游戏会在后台重试，本地玩法和 RL 首领仍可使用。首次启动生成的凭据由 Windows 加密后保存在 `%LOCALAPPDATA%\AesirWarden\Saved\Companion\Guest-v1.bin`，同一用户再次启动时会复用。删除此文件或换电脑会建立新的访客身份，分发时只需分享原始压缩包。

已有手动配置优先。默认服务地址和角色配置见 [DefaultGame.ini](Config/DefaultGame.ini) 的 `[Aesir.Companion]`。若提示尚未关联存档，在对话框输入 `/绑定 <服务已授权的存档 UUID>`。本地连接资料位于 `%LOCALAPPDATA%\AesirWarden\Companion\Connection.json`。使用 Bearer 身份时通过 `AESIR_NPC_BEARER_TOKEN` 注入凭据，勿将密钥写入仓库或发行包。

本机联调时，先按[服务端 README](https://github.com/YYchainsAw/aesir-ai-service#readme)启动开发实例，再在发行包目录运行以下命令。示例 ID 只对应本地开发配置，关闭当前 PowerShell 窗口即可结束本次环境覆盖。

```powershell
$env:AESIR_NPC_BASE_URL = 'http://127.0.0.1:8011'
$env:AESIR_NPC_SAVE_ID = '22222222-2222-4222-8222-222222222222'
.\AesirWarden.exe
```

## 从源码恢复工程

**公开仓库不含完整可运行的游戏资产。** 仓库收录 C++、配置、工具、文档和部分项目制作的 UE 资产。完整关卡、外部 Actor、第三方模型、动画、特效和本地推理发行目录需单独恢复。Git LFS 只能取回已纳入版本管理的文件。

1. 准备 Windows、UE 5.9、Visual Studio 的 C++ 游戏开发工具和 Git LFS。克隆后在仓库根目录执行 `git lfs install` 和 `git lfs pull`。
2. 使用与当前工程匹配且有权使用的资产快照恢复 `Content`，保留原始包路径，包括 Main 地图的外部 Actor 和 Object。核对[资产来源](Docs/01_Project_Overview/05_CreditsAndProvenance.md)及[基线恢复流程](Docs/05_Development_Guide/15_ProjectBaselineRecovery.md)。早期基线记录针对 UE 5.8，当前版本以 [uproject](AesirWarden.uproject) 为准。
3. 需要本地 RL 时，在编译前恢复 `ThirdParty/BossPolicy/WindowsFast` 全目录。若缺少该目录的 `release-manifest.json`，构建逻辑会选择 `ThirdParty/BossPolicy/Windows`。核对[构建定义](Source/AesirWarden/AesirWarden.Build.cs)中的包指纹。
4. 编译后在编辑器中运行[资产检查脚本](Scripts/Editor/verify_project_baseline.py)，查看 `Saved/Baseline/AssetAudit.json`。缺失资源先按原路径恢复，再进入关卡。

### 编译与启动

从工程根目录打开 PowerShell，按本机安装位置修改 `$ue`。以下示例共用同一终端。

```powershell
$ue = 'C:\Program Files\Epic Games\UE_5.9\Engine'
$project = (Resolve-Path '.\AesirWarden.uproject').Path
& "$ue\Build\BatchFiles\Build.bat" AesirWardenEditor Win64 Development "-Project=$project" -WaitMutex
& "$ue\Binaries\Win64\UnrealEditor.exe" $project /Game/Main -game
```

艾莉的对话动画由 8 种表情与 5 种动作组合而成。需要重新生成时，先准备 Sparrow 角色和探索动作，依次检查[角色设置](Scripts/Editor/setup_alice_sparrow.py)、[探索动作](Scripts/Editor/setup_companion_exploration.py)和[对话烘焙脚本](Scripts/Editor/setup_alice_dialogue.py)。默认会保留兼容资产，显式传入 `-AesirRebakeDialogue` 才会刷新已有组合的面部轨道。烘焙后重新 Cook。

### 开发快捷启动

编译编辑器目标并恢复对应地图后，可双击 [Scripts/Launch](Scripts/Launch) 中的脚本。若脚本找不到引擎，请将环境变量 `UE_5_9_ROOT` 设为包含 `Engine` 子目录的 UE 5.9 安装目录。

| 脚本 | 启动位置 |
| --- | --- |
| [Play-PlayerCombat.cmd](Scripts/Launch/Play-PlayerCombat.cmd) | 战斗教学检查点 |
| [Play-Alice.cmd](Scripts/Launch/Play-Alice.cmd) | 营火附近，方便测试艾莉互动 |
| [Play-BossCombat.cmd](Scripts/Launch/Play-BossCombat.cmd) | Boss 检查点，沿用项目默认策略 |
| [Play-BossCombat-RL.cmd](Scripts/Launch/Play-BossCombat-RL.cmd) | Boss 检查点，显式启用托管 RL |
| [Play-Journey-RL.cmd](Scripts/Launch/Play-Journey-RL.cmd) | 完整主线，显式启用托管 RL |
| [Preview-Animations.cmd](Scripts/Launch/Preview-Animations.cmd) | [动画预览关卡](Scripts/Editor/AnimationPreview.md)，首次使用前需生成地图 |

### 自动化测试和发行构建

```powershell
& "$ue\Binaries\Win64\UnrealEditor-Cmd.exe" $project -NoSplash -NoP4 -NoSound -NullRHI -Unattended -NoPause "-ExecCmds=Automation RunTests Aesir.Companion.AliceDialogue+Aesir.Companion.ScopedProtocol" "-TestExit=Automation Test Queue Empty"
```

完成编辑器检查后，使用新的输出目录制作 Win64 Shipping 包。

```powershell
$release = Join-Path (Split-Path $PWD -Parent) ('AesirWarden-Shipping-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
& "$ue\Build\BatchFiles\RunUAT.bat" BuildCookRun "-project=$project" -platform=Win64 -clientconfig=Shipping -map=/Game/Main -build -cook -stage -pak -iostore -archive "-archivedirectory=$release" -compressed -prereqs -nodebuginfo -noP4 -unattended -utf8output
```

## 验收与排查

| 现象 | 优先检查 |
| --- | --- |
| 地图空白、角色或动作缺失 | 比对授权资产快照、外部 Actor 和资源引用，查看资产检查报告 |
| Boss 进入行为树回退 | 检查 `AesirWarden/Binaries/Win64/BossPolicy` 完整性、端口与模型加载状态，参考[回退验证](Docs/05_Development_Guide/16_BossPolicyFallbackVerification.md) |
| 艾莉能战斗但无法聊天 | 分别验证服务 `/health` 和 `/v1/scoped/context`，核对游戏、角色、存档授权及登录凭据 |
| 有回复但缺少表情 | 检查响应中的 `presentation`、本地动画组合与 Cook 结果 |
| 重试或结算异常 | 分别检查[胜败流程](Docs/05_Development_Guide/17_MatchResultSetup.md)和 [BT 基线验收](Docs/05_Development_Guide/18_WindowsBTBaseline.md) |

发行验收应覆盖从营火到首领战的完整路线、战败重试、胜利处决、艾莉在线对话和断网表现。对照测试时分别记录实际生效的策略、模型风格和回退原因，避免把回退局计入 RL 样本。
