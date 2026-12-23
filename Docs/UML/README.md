# UML源与预览

> 当前基线：分析文档 `Word/AesirWarden需求分析文档_v1.3.docx` 与同版图源 `Word/AesirWarden_UML_v1.3.drawio`（2026-12-23 增补 A13 活动图，21 页）；设计图基线为 UE 提交 `8b7ce0d`（2026-12-23）及服务文档基线 `main@b641b2f`。旧 v1.2 Word 已归档到 `Word/Archive/`，历史数值仅作过程记录。

2026-10-21按用户要求同步[部署扩展](../02_Design_Doc/TDD/06_Deployment.md)及[NPC交互演进](../02_Design_Doc/TDD/07_NPCInteractionEvolution.md)：A01/A04/A06/A10已通过MCP修改原文件，新增A11部署及A12a/b语音生命周期，均由draw.io Desktop从源逐页导出。新增身份、持久幂等、同步与语音表达需求目标，代码/协议/运行状态仍按两仓正文及检查记录，不把图形完成视为实现验收。

2026-12-23按课程 v1.3 修订同步：`Docs/UML/src` 与 `Docs/UML/png` 中 A05、A06、A08a/b、A09a/b、A10a/b/c、A12a/b 已更新为 v1.3 内容并重新导出；新增 **A13 G-UC-06 重试活动图** 与 **D20 项目结构（包/组件）图**。分析模型现为 13 份本地 `.drawio` 源共 21 页，设计模型为 D13～D20 八图。PNG 嵌入可编辑 XML，逐页由 draw.io Desktop 32.4.1 导出。

分析模型先看 A08a 主流程及 A08b 恢复子状态机，再看 A05、A06 及[重试对象分析](../09_Course_Analysis/01_RetryObjectAnalysis.md)理解职责；A13 把 G-UC-06 的步骤与失败出口展开为活动图。课程整合内容见 [Word需求文档修订副本](../09_Course_Analysis/Word/AesirWarden需求分析文档_v1.3.docx)。模型表达需求与分析，不表示同名类已实现；成员最终语义接受与运行验收状态见[建模与修订记录](../09_Course_Analysis/03_AIModelingEvidence.md)和[验证矩阵](../06_Test_Doc/01_VerificationMatrix.md)。

## 设计类图与用例追踪

2026-11-11补充设计层视图；2026-12-23 更新 D13～D16 至 UE 提交 `8b7ce0d`，保留 D17/D18 为服务仓历史快照 `26e4b8d` 并在图中注明。D13～D18按代码中可核验的类、方法及调用绘制；D19是重试的拟议设计，并非现有实现；D20为逻辑包/组件视图（UE 单一模块内目录分包，Python 服务为独立仓库）。图内关系和范围不是运行验收。逐个用例的需求、分析对象、设计图、源码证据及差距见[设计类图追踪](../09_Course_Analysis/04_DesignClassTraceability.md)。

| 图 | 设计范围 | 可编辑源 | Desktop导出 |
| --- | --- | --- | --- |
| D13 | 游戏流程与结果（含当前重试入口与结果接线） | [源](src/13_GameDesignClasses.drawio) | [PNG](png/13_GameDesignClasses.drawio.png) |
| D14 | Boss策略与共享执行 | [源](src/14_BossDesignClasses.drawio) | [PNG](png/14_BossDesignClasses.drawio.png) |
| D15 | 同伴文本、战斗、执行回执与本地存档链接 | [源](src/15_CompanionDesignClasses.drawio) | [PNG](png/15_CompanionDesignClasses.drawio.png) |
| D16 | 玩家战斗 | [源](src/16_PlayerCombatDesignClasses.drawio) | [PNG](png/16_PlayerCombatDesignClasses.drawio.png) |
| D17 | NPC服务历史基线（`aesir-ai-service@26e4b8d`，2026-10-23） | [源](src/17_NPCServiceDesignClasses.drawio) | [PNG](png/17_NPCServiceDesignClasses.drawio.png) |
| D18 | Boss服务训练与推理历史基线（同上历史快照） | [源](src/18_BossServiceDesignClasses.drawio) | [PNG](png/18_BossServiceDesignClasses.drawio.png) |
| D19 | 重试恢复拟议设计，待实现和审查；现行实现见 D13、活动流见 A13 | [源](src/19_RetryProposedDesignClasses.drawio) | [PNG](png/19_RetryProposedDesignClasses.drawio.png) |
| D20 | 项目结构（逻辑包/组件及权威边界） | [源](src/D20_ProjectStructureComponents.drawio) | [PNG](png/D20_ProjectStructureComponents.drawio.png) |

## 当前分析模型

图标识使用A01～A13及分页后缀，Word中的阅读图面可由同一源图分段排列。回填 [Word v1.3](../09_Course_Analysis/Word/AesirWarden需求分析文档_v1.3.docx) 的实际版本与分页见[建模记录](../09_Course_Analysis/03_AIModelingEvidence.md)。UC、BR、对象约束和测试映射见[逐项追踪](../09_Course_Analysis/02_Traceability.md)。

| 模型 / 阅读图号 | 目的与覆盖 | 可编辑源及页 | Desktop预览 |
| --- | --- | --- | --- |
| A01 / 图1 整组用例 | UE、RL与NPC整组边界；23FR与摘要到18主要UC的映射 | [源](src/01_ProjectUseCases.drawio) | [图](png/01_ProjectUseCases.drawio.png) |
| A02 / 图2 游戏用例 | 聚焦G-UC-01～08；退出/重试条件由规则定义。NPC需求仍由A01/A04展示 | [源](src/02_GameUseCases.drawio) | [图](png/02_GameUseCases.drawio.png) |
| A03a / 图3a RL训练与选模用例 | 训练及候选模型选择，保留include/extend方向与条件 | [源](src/03_BossRLUseCases.drawio)，第1页“训练与选模” | [图](png/03a_BossRLTrainingUseCases.drawio.png) |
| A03b / 图3b RL部署与回退用例 | 冻结模型接入UE、在线决策与故障回退 | 同一[A03源](src/03_BossRLUseCases.drawio)，第2页“部署与回退” | [图](png/03b_BossRLDeploymentUseCases.drawio.png) |
| A03c / 图3c RL独立评估用例 | 独立样本与UE对照，和A03a/b共同覆盖R-UC-01～03 | 同一[A03源](src/03_BossRLUseCases.drawio)，第3页“独立评估” | [图](png/03c_BossRLEvaluationUseCases.drawio.png) |
| A04 / 图4 NPC用例 | NPC-UC01～07；服务局部由UE代玩家发起交互，另含调试人员与可选外部后端。玩家位于A01总览 | [源](src/04_NPCUseCases.drawio) | [图](png/04_NPCUseCases.drawio.png) |
| A05 / 图5 游戏分析类 | 会话、当前游玩、遭遇、结果、策略段；`currentPlaythrough: 0..1`、Playthrough—BossEncounter为1对0..1 | [源](src/05_GameAnalysisClasses.drawio) | [图](png/05_GameAnalysisClasses.drawio.png) |
| A06 / 图6 NPC分析类 | 指令内容与执行记录分开；技能条件引用、角色作用域、真实回执和记忆边界 | [源](src/06_NPCAnalysisClasses.drawio) | [图](png/06_NPCAnalysisClasses.drawio.png) |
| A07a / 图7a RL训练与部署分析类 | 训练、产物、选模、冻结部署与评估 | [源](src/07_BossRLAnalysisClasses.drawio)，第1页“训练选模与部署” | [图](png/07a_BossRLTrainingClasses.drawio.png) |
| A07b / 图7b RL遭遇分析类 | 遭遇、策略段及同源决策记录 | 同一[A07源](src/07_BossRLAnalysisClasses.drawio)，第2页“遭遇与决策记录” | [图](png/07b_BossRLEncounterClasses.drawio.png) |
| A08a / 图8a 游戏主流程状态机 | 菜单/开场/探索/入场/战斗/结算/恢复；开场失败`openFail`与入场失败`introFail`均进入Recovery | [源](src/08_GameFlowState.drawio)，第1页“主流程” | [图](png/08a_GameFlowState.drawio.png) |
| A08b / 图8b 恢复子状态机 | 起点/菜单恢复、RecoveryError与MenuRecoveryError的可重试/菜单/退出出口 | 同一[A08源](src/08_GameFlowState.drawio)，第2页“恢复子状态机” | [图](png/08b_RecoveryState.drawio.png) |
| A09a / 图9a Boss决策循环与回退 | 并发决策循环、第三次连续故障切BT、生命周期事件取消 | [源](src/09_BossFallbackSequence.drawio)，第1页“A09a” | [图](png/09a_BossFallbackSequence.drawio.png) |
| A09b / 图9b Boss单次请求的应答、失效与超时 | alt 表达响应/超时/非法/无动作/迟到；故障累计互斥 | 同一[A09源](src/09_BossFallbackSequence.drawio)，第2页“A09b” | [图](png/09b_BossFallbackSequence.drawio.png) |
| A10a / 图10a 作用域校验与指令登记 | 越权/同键回放/首次有效请求、持久记录与条件监听入口 | [源](src/10_NPCExecutionSequence.drawio)，第1页“A10a” | [图](png/10a_NPCExecutionSequence.drawio.png) |
| A10b / 图10b 条件复核与真实执行 | 本地监听、触发复核、rejected/started/hit/completed/failed/cancelled | 同一[A10源](src/10_NPCExecutionSequence.drawio)，第2页“A10b” | [图](png/10b_NPCExecutionSequence.drawio.png) |
| A10c / 图10c 回执合并与持久确认 | 回执去重、乱序补记、终态唯一与确认后移除队列 | 同一[A10源](src/10_NPCExecutionSequence.drawio)，第3页“A10c” | [图](png/10c_NPCExecutionSequence.drawio.png) |
| A11 / 图11 AI部署 | 玩家本机、远程NPC及外部后端；UE世界权威、服务持久状态、同一认证入口与后置TTS | [源](src/11_AIDeployment.drawio)，部署与权威边界页 | [图](png/11_AIDeployment.drawio.png) |
| A12a / 图12a NPC输入与生成 | NPC-UC01/03细化：身份/排队、最终转写、上下文、delta/meta与完整提交边界；alt 区分文本/语音与澄清/失败 | [源](src/12_NPCVoiceLifecycle.drawio)，第1页“输入与生成” | [图](png/12a_NPCInputGeneration.drawio.png) |
| A12b / 图12b NPC播放与打断 | 已采纳后置回复：确认文本、并发合成/有序播放、取消及迟到片段丢弃 | 同一[A12源](src/12_NPCVoiceLifecycle.drawio)，第2页“播放与打断” | [图](png/12b_NPCPlaybackInterruption.drawio.png) |
| A13 / 图13 G-UC-06重试活动图 | 泳道职责：结算边界受理、协调者失效旧局、恢复边界准备起点、失败/菜单出口、身份核对后发布新游玩 | [源](src/A13_RetryActivityDiagram.drawio) | [图](png/A13_RetryActivityDiagram.drawio.png) |

分析模型共 21 页，含 A13。合并图册、分图、PNG 及 Word 插图按页核对模型。运行结果按[验证矩阵](../06_Test_Doc/01_VerificationMatrix.md)记录。

用例、类及状态图以直线和斜直线为主，时序消息保持水平。A03/A07/A08/A09/A10/A12通过分页减少交叉，不改变需求覆盖和关系语义。多页文件需在Desktop中逐页导出，每页预览文件名见上表。

## 语义与来源边界

- A05只对本课程单Boss关卡声明多重性，不把普通关联推广为只有一个遭遇；`currentPlaythrough: 0..1` 仅指向已就绪且未终局的游玩；普通关联不承诺结束对象时删除历史记录。
- A06保留DEC-03：具体技能数量未冻结。普通指令可不引用技能，施法必须引用获准技能；0..*配条件约束，不表示所有指令均可零技能。
- A07一条评估运行对应一个冻结策略条件；选模依据仅来自Selection样本，独立样本不反用于本次选模。BT段可无模型部署，回退战局独立归组。
- A08a 仅在失败结算时允许重试。G-UC-06 直接恢复营火探索，跳过菜单和开场。有阶段检查点时选择“从头开始”。A08b 描述目标出口，菜单失败时的重试指再次恢复菜单。
- A09阈值3、合法响应清零和BT保持到终局由DEC-02确认；周期/超时沿用契约配置，不是实测延迟。
- A10阶段回执是目标模型，当前协议枚举与目标仍有差异，见[服务交界](../02_Design_Doc/TDD/05_NetworkNote.md)。事件幂等键与执行去重键分别处理；有限缓存不承诺跨重启永久恰好一次。
- A13 中，忙碌时重复点击不新建尝试。失败后主动再试更换标识并回到步骤 2。D13 记录现行重载守卫和回调，D19 是拟议分工。C-08c、EXIT-03、真实在途响应仍待测。
- A10b 描述目标交互。当前 0.4 战斗回执为 accepted、executed、rejected、expired 和 cancelled。阶段扩展见 Word §5.9.2。D20 标明 NPC 默认本机联调，A11 展示远程部署目标。

NPC模型依据课程报告和已登记服务版本建立课程视图，不无说明覆盖Python仓库的权威模型。输入版本与未决项见[需求来源](../09_Course_Analysis/README.md#需求来源)。

## EVO-20261021模型同步计划

2026-10-21用户采纳的20项与既有NPC-UC01～07步骤/异常流的对应已写入演进页，随后明确要求修改Word、经MCP更新图源并Desktop导出。以下图形已按目标职责同步；表述的机制仍待代码/协议实施和运行验收。D/V/G/M/C为学习项，不新增20个业务用例，原23FR/18UC及NPC9FR/7UC计数保留。

| 模型 / 实际页 | 同步级别与最小修改 | 对应学习项 / 用例 |
| --- | --- | --- |
| [A06](src/06_NPCAnalysisClasses.drawio)，分析模型 | 已同步目标：认证玩家/存档分支的可变状态归属、共享只读人格与私有记忆/关系、来源/确认/重置世代、交互请求/逻辑命令/回执关联。分析对象不强制映射同名实现类 | D1/D3、G4、M2～M4、C1/C2；NPC-UC01/02/05/06/07 |
| [A10](src/10_NPCExecutionSequence.drawio)，分析时序 | 已同步目标：认证、原结果回放、持久确认与乱序合并；条件登记→本地监听→触发复核GAS/目标/遭遇/TTL；接受≠执行≠命中≠完成 | D2、G1～G4、C1～C3；NPC-UC02/04/05，关联旧局隔离 |
| [A04](src/04_NPCUseCases.drawio)，分析模型 | 已小幅同步：远程/认证前置、最终转写、后置TTS/VAD/打断，仍保留7UC | V1～V4、C1；NPC-UC01/03 |
| [A01](src/01_ProjectUseCases.drawio)，分析模型 | 已小幅同步正式远程NPC/本地Boss边界及EVO范围，仍保留18主要UC | G1、C1；整组范围，不改变Boss研究语义 |
| Python UML-11，服务用例 | 已在Python源表达外部ASR协作与后置TTS，保留UC-01～07 | V1～V4、C1；UE NPC-UC01/03对应服务UC-01/03 |
| Python UML-12a/b，领域对象/对象实例 | 已在Python源表达认证作用域、共享人格/私有状态、来源/版本/重置、稳定命令/回执及跨玩家对象例 | D1/D3、G4、M1～M4、C1～C3；NPC-UC01/02/05/06/07 |
| Python UML-14，记忆重置协作 | 已在Python源表达归属、屏障、旧写入拒绝；仍区分现行部分失败，不冒充已实现原子事务 | M3/M4、C1/C3；NPC-UC07/服务UC-07 |
| Python UML-15，指令与回执协作 | 已在Python源表达持久去重/回放、确认、条件触发和乱序合并；现有枚举与目标阶段分开 | G3/G4、C1/C2；NPC-UC02/04/05 |

Python图源仍在该仓`docs/design/uml/src`维护，页名/预览与修改要求见其UML索引；本仓不复制或另存一套源。

本次新增以下目标视图，图源和预览已列入上表，不增加业务UC：

1. A11部署图：玩家本机UE/GAS/BT、Boss推理进程、本地采集/播放/后置VAD，远程NPC认证/API/持久存储与同步，以及外部LLM/ASR/后置TTS。标明回环HTTP、远程HTTPS/SSE、权威位置、同一认证入口和凭据边界，不用Technical历史组件图冒充正式部署图。
2. A12a/b对话/语音生命周期时序：既有UC01/03的细化，表达排队、临时/最终转写、delta/meta、确认文本合成/有序播放、按回复打断及重试/读档后的迟到结果丢弃；生成、播放和动作结果分开。额外状态图未创建，避免机械增加图数。
3. A13重试活动图与D20包/组件图：2026-12-23 为课程汇报补齐的活动模型与项目结构视图；A13不替代A08状态图，D20为逻辑视图，不替代A11部署图。

A02/A05/A08游戏业务主体保持，已有重试/旧身份失效规则只需关联新交互时序；若实际恢复职责变化再局部修订。A03/A07/A09的Boss训练、冻结策略、共享执行与回退语义不因本次NPC演进改变，原DEP本地交付的待同步仍保留。Technical中的GAS及Boss共享执行图继续作为历史参考。

本次已按“后续维护”保存图源并逐页Desktop导出。Desktop 32.4.1的CLI页号从1开始，MCP页索引仍从0开始，不能沿用旧CLI页号导致错页。当前分析源为13份文件21页（A01～A13），设计源为D13～D20八图；历史14/17页计数仅保留在过程记录中。

## 旧图处置

| 旧UE PNG | 本轮去向 |
| --- | --- |
| 01项目、02游戏用例 | 由A01/A02替代；旧版备份已清理，关键来源与修订说明见[建模与修订记录](../09_Course_Analysis/03_AIModelingEvidence.md) |
| 03游戏概念模型 | 由A05及CRC/关系分析替代；旧版备份已清理 |
| 07 RL用例、08 RL概念模型 | 由A03/A07替代；旧版备份已清理 |
| 04组件、05 GAS、06共享执行时序 | 移至[Technical技术参考](Technical/README.md)，正文已更新引用 |

旧PNG没有可核验的原提示与本地可编辑源，本轮不把它们补记为历史A1或人工审查成果。外部原Word及其9张旧内嵌图保留；课程分析目录中旧 v1.2 Word 已归档为 `Word/Archive/AesirWarden需求分析文档_v1.2.docx`，当前提交以 v1.3 为准。图形和运行证据分开。

## 后续维护

1. 修改规则所属GDD/契约，更新BR/UC与未决登记；影响对象或分支时同步模型与追踪。
2. 通过draw.io MCP修改src相应页，确认已落盘；不能把打开编辑器当成本地已保存。无MCP时可直接维护 `.drawio` XML，但需用 Desktop 导出并目视检查。
3. 用draw.io Desktop从该源导出PNG并嵌入XML，保留源；不要只手改预览。
4. 检查关系双向读法、守卫、端点、文字和遮挡；原稿、实际审查与修订证据按真实阶段留存。

Word版本 v1.3（2026-12-23 增补 A13）共21张内嵌模型图，按阅读需要由同源图片分段；逐页检查与实际修订见[建模与修订记录](../09_Course_Analysis/03_AIModelingEvidence.md)。成员语义接受与游戏/服务/实验运行验收仍待完成。
