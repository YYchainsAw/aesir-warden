# Boss 本地推理与快速进场

## 开发包启动

使用 Windows 包内的 `Play-RL.cmd`，或在 Win64 游戏程序后附加以下参数。

```text
/Game/Main -AesirBossManaged -AesirBossPolicy=RL -AesirBossRequestTimeout=0.75
```

保留原有纯 BT 模式和外部 HTTP 服务模式。托管模式随 GameInstance 在后台启动，验证可执行文件、发布清单和三种风格的健康响应。日志中的 `startup_seconds` 包括主线程能进行首次健康检查之前的关卡加载时间。另查 `Boss bundle validated` 和 `Boss startup timing` 可区分校验、进程创建与就绪等待。

第一次决策请求时服务还在启动，控制器会中止这段 RL 遥测，记录 `local_process_starting_at_decision`，启动新的 Fallback 段并在本次遭遇内保持 BT。服务继续在后台启动。下一次遭遇重新检查状态。对照实验须独立标注这些回退样本。

## 恢复与构建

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

默认执行正常 RL、重试、风格切换、快速进场、端口占用、程序缺失、清单被改、进程崩溃八项。快速进场单独使用 `--cases EarlyEntry`。该用例在开发测试构建中暂停健康检查，跳过菜单等待，确认进入战斗一秒内 BT 已接管才恢复健康检查。随后检查服务迟到、本局 BT 实际动作、伤害、唯一结算及子进程退出。
