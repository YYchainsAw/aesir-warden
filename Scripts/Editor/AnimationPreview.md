# 动画预览场

使用 UE 5.9 Editor 构建。在 [Scripts/Launch](../Launch) 目录双击 [Preview-Animations.cmd](../Launch/Preview-Animations.cmd)，或在编辑器打开 `/Game/Aesir/Maps/AnimationPreview` 后点击播放。启动脚本支持通过环境变量 `UE_5_9_ROOT` 指定引擎安装目录。该关卡供本地预览，主地图与默认 GameMode 保持原状。

## 预览操作

| 按键 | 功能 |
| --- | --- |
| 1 / 2 / 3 | 切换玩家、Boss、艾莉，分别记住上次选中的动作 |
| L / V | 搜索动作或 Niagara 系统。输入英文名称中的字母和数字，可省略下划线和连字符。左右键切换匹配项，回车选中，Tab 取消 |
| ← / →，Q / E | 上下一个动作，上一组或下一组 |
| M | 对照 Boss 同名的 IP 和 RM 版本。素材只有一个版本时会提示 |
| 空格，逗号 / 句号 | 暂停或继续，按源采样帧率前后步进 |
| ↑ / ↓，R | 调速度，重新播放 |
| A / D，W / S，I / K | 环绕、远近、俯仰 |
| C，T，H | 跟随根骨或固定镜头，标示武器挂点，隐藏或显示界面 |
| Z / X，F | 切换或重触发特效。按 V 后输入 Off 并回车可关闭特效 |

可先试玩家 `ChargeAttack`、Boss `AttackCombo7Stage1Complete` 和艾莉 `RMB`。预览使用单序列播放，未运行战斗 AI、伤害检测、箭矢生成或完整瞄准混合。单次特效可用 F 手动测试时机。叠加片段需在后续动画蓝图中结合基础姿势检查。

## 在本地重建

1. 让 `Animations` 和 `AesirWarden_UE59` 位于同一父目录。源工程需装好 SimpleSwordShieldAnim、GreatSwordAnimV1、ParagonSparrow、SlashTrail_SoftTofu。目标工程需有现用的三个 Paragon 角色和已重定向的基础动作。
2. 关闭目标工程，在源工程的 UE Python 环境执行 `Scripts/Editor/migrate_preview_sources.py`。保留包原路径并跳过已存在的文件。UE 5.9 已无法加载的 Orion_Proto_Retarget 旧 Rig 不参与迁移。
3. 编译 AesirWardenEditor，在目标工程中打开空关卡，保存其他编辑后执行 `Scripts/Editor/setup_animation_preview.py`。脚本仅补齐缺失动作，检查目标骨架和时长。预览关卡已存在时会保留它。
4. 动画、原始素材、本地关卡和录像均不随公开仓库分发。请勿强制添加被忽略的授权资源。
