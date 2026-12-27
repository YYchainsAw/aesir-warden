# Boss 本地推理与快速进场

## 开发包启动

Windows 游戏与 PIE 默认使用本地 RL。直接启动游戏即可。在源码工程根目录运行 `.\Scripts\Launch\Play-PlayerCombat.cmd boss` 从 Boss 检查点体验，追加 `BT` 可对照行为树。

- `-AesirBossPolicy=BT` 禁用本地推理进程，直接运行行为树。
- `-AesirBossPolicy=RL -AesirBossServiceUrl=http://127.0.0.1:18012` 连接另行启动的本地测试服务。省略外部服务参数时，默认按 `[Aesir.BossProcess] Enabled=true` 托管。旧参数 `-AesirBossManaged` 仍可显式启用托管。
- 托管模式的请求超时默认为 0.75 秒，可用 `-AesirBossRequestTimeout=0.75` 覆盖。

游戏在 GameInstance 初始化时异步校验并启动本地进程，主菜单、重试和切换关卡复用同一进程，退出时仅清理游戏自己启动的进程。日志里的 `startup_seconds` 包括关卡加载占用主线程的时间。用 `Boss bundle validated` 和 `Boss startup timing` 区分校验、进程创建与就绪等待。

第一次决策时服务仍在启动，客户端按 0.25 秒的决策周期复查，最长等待 2 秒，不阻塞主线程。就绪后采集最新观测，沿用当前 RL 回合。启动明确失败时直接切换 BT，等待超时记录 `local_process_startup_grace_expired`。回退会结束 RL 回合并创建独立的 Fallback 回合，本场不再切回 RL。下一场重新检查就绪状态。

## 托管进程与日志

[AI 服务源码](https://github.com/YYchainsAw/aesir-ai-service) 独立维护。`UAesirBossProcessSubsystem` 校验推理程序与发布清单的 SHA256，启动后通过 `/health` 核对模型、版本及接口信息。进程日志写入 `Saved/Logs/BossProcess-*.log`。编辑器联调可用 `-AesirBossExecutable="D:/path with spaces/aesir-boss-policy.exe"` 指向匹配的完整推理包。

[DefaultGame.ini](../../Config/DefaultGame.ini) 的 `[Aesir.BossProcess]` 将 `StartupTimeoutSeconds` 设为 300 秒，允许范围为 1 至 300 秒。该值限制后台进程的启动时间，首次战斗决策仍只额外等待最多 2 秒。

## 恢复与构建

保留完整的 `aesir-boss-policy.exe`、`release-manifest.json` 和 `_internal/`。Win64 游戏构建会将推理包复制到游戏可执行文件旁的 `BossPolicy/`。原始 Windows 包对应 AI 服务提交 `723b56b` 的 `boss-sim-007` 三种风格（`balanced`、`aggressive`、`defensive`）。更换原始包时，按可信发布记录更新 `DefaultGame.ini` 中的 `ExecutableSHA256` 和 `ManifestSHA256`。

- UE 构建时如果存在 `ThirdParty/BossPolicy/WindowsFast/release-manifest.json`，优先选择该目录。否则沿用原 `Windows` 目录和 DefaultGame.ini 中的发布指纹。两个目录均为本地依赖，未提交 Git。
- 快速包的 EXE 与清单指纹固定在 `Source/AesirWarden/AesirWarden.Build.cs`。将已验收的 WindowsFast 整目录恢复到原位后，重新编译游戏和编辑器。打包时只需要构建收据中的 BossPolicy 文件。避免把旧版本遗留的整个 Binaries 目录叠加进新包。
- 在只有原始 sim007 三风格包时，可从工程根目录运行下述命令重建。导出环境使用项目 AI 服务的 Python 3.11 环境，含 torch 2.7.1、sb3-contrib 和 stable-baselines3 2.7.1。构建环境单独创建，避免把训练库带进产物。

```powershell
py -3.11 -m venv Saved/BossBuilder
& Saved/BossBuilder/Scripts/python.exe -m pip install pyinstaller==6.22.3 pyinstaller-hooks-contrib==2026.11
# 在已激活的 AI 服务 Python 3.11 虚拟环境中执行
python Scripts/Boss/build_fast_policy.py --builder Saved/BossBuilder/Scripts/python.exe
```

导出器只接受已固定的源清单与模型 SHA256。提取两层 64 单元 tanh 隐层及 9 个动作输出，保留原始模型标识和动作掩码，屏蔽 UseAbility，全锁定时返回 state_locked。构建前对照原 MaskablePPO 的确定性输出，覆盖全部 512 种掩码、随机连续输入和本地实战观测。默认从 `Saved/AesirTelemetry/BossEpisodes` 采样，也可通过 `--episodes` 指定遥测目录。Python 标量运算与原 float32 运算有舍入差异，样本一致性不能证明任意输入均一致。

默认输出目录必须不存在。已有发布包时可用 `--output` 在新目录构建候选。重新构建后对比输出的两个 SHA256 和 Build.cs 中的固定值，环境或源文件变化可能导致指纹改变。新发布需审核后更新固定值并重新编译，保留校验机制。

## 回归

```powershell
py -3.11 Scripts/Boss/verify_boss_managed_package.py --package <Windows目录>
```

默认执行正常 RL、重试、风格切换、快速进场、启动超时、端口占用、程序缺失、清单被改、进程崩溃九项。使用 `--cases EarlyEntry,StartupTimeout` 单独验证启动时序。前者在首次决策等待后恢复健康检查，要求同一场 RL 回合产生有效动作。后者持续延迟直至 BT 接管，检查迟到的服务不会改变本场策略。两者都检查子进程退出。
