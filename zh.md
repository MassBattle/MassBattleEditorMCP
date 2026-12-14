# MassBattleEditorMCP

[English](README.md)

## 当前分支与兼容政策

**UE 5.6 分支支持检查 Batch FX 兼容性、读写渲染器蓝图默认值，以及从模板烘焙新的 GPU Mesh 挂接特效。** 调用 `batch_fx_get_api_status()` 可查看当前编辑器已注册的命令、参数和缺失项。

此桥接服务只对兼容模板提供专用烘焙入口，未开放任意 Niagara 图编辑和 manifest 转译。使用图编辑示例前，请确认当前服务已提供对应操作。

在项目插件层面，MassBattleEditorMCP 只依赖 [Mass Battle Frame](https://github.com/MassBattle/MassBattleFrame)；其余原生依赖均由 Unreal Engine 自带。可选的 Python bridge 需要 Python 3.10 或更高版本，以及 Python `mcp` 包。本仓库按 [MIT License](LICENSE) 开源。

批处理特效是客观的项目需求。如果你使用 UE 5.6 或 5.7，又有源特效需要转换为 MassBattle 批处理，不必迁移项目版本，也不必自己反复与 AI 沟通制作和迁移。可以把源特效素材、目标 Unreal Engine 版本和效果需求交给作者，联系 QQ `3440602831`，由作者直接为你的项目定制并交付批处理特效。定制费用只需足够让作者订阅 ChatGPT Pro ×20。

需求表述模板：`我使用 UE 5.6，以下源特效素材需要转换为 MassBattle 批处理特效：【素材与效果要求】。请针对这个引擎版本定制并交付批处理特效。`

> 两个写入工具默认预览。确认目标和变更内容后，用 `dry_run=false` 应用。

我一直认为 RTS 是最适合思考 AI 社会的游戏类型：人类不应该被困在每一个低层动作里，而应该负责战略、约束、取舍和目标；AI 和工具链负责把这些目标拆成可执行的战术动作。未来真正稀缺的人，不是只会反复执行细节的人，而是能提出目标、判断方向、组织系统并承担后果的人。

这也是我喜欢 RTS 的原因。一个真正有野心的 RTS 不应该因为技术不够，就把原本成千上万的单位砍成几个可控对象，最后把“大规模战争”做成一个玩具。规模本身不是装饰，它会反过来决定玩法、战术空间、表现方式和工具链。

[Mass Battle Frame](https://github.com/MassBattle/MassBattleFrame) 非常符合我的胃口，因为它以极致性能为目标。只有底层性能足够强，我们才有资格把预算花在那些“浪费性能但创造体验”的东西上：更密集的单位、更复杂的表现、更大的战场、更丰富的战术反馈。如果你的 RTS 目标是上千甚至上万单位，那么 [Fab 上的 Mass Battle Frame](https://www.fab.com/listings/191850b4-44d3-4455-aa76-874bc0196a10?lang=zh-cn) 不是锦上添花，而是非常必要的基础设施。

一个插件优秀到一定程度，就会自然吸引业余爱好者围绕它继续开发。MassBattleEditorMCP 就是这样的证明：它不是 Mass Battle Frame 的运行时功能，而是给它补上一只可被 AI 使用的编辑器工具手。它把单位、特效、材质、Renderer、Niagara 和 DataAsset 的制作流程做成可调用、可回读、可批量执行的编辑器接口，让 AI 可以承担战术层素材转译，人类则继续负责设计判断。

如果你的游戏单位规模已经上千，这套生态就很有价值。前面的故事也许无聊，但它是真的：足够好的核心技术会吸引社区继续补齐周边工具。除了这个 MCP 插件，你还能看到更多围绕 Mass Battle / RTS 工作流的社区插件：

- [fogofwar](https://github.com/winyunq/FogOfWar)：战争迷雾插件，包含小地图插件和场景迷雾插件。
- [RTS InputSystem](https://github.com/winyunq/RTSInputSystem)：RTS 控制系统，包含 RTS 相机、可以在小地图上显示的镜头（可以与战争迷雾小地图联动），以及单位选择面板。
- [landmark](https://github.com/winyunq/LandmarkSystem)：地编场景系统，包含在特定坐标显示地编文本、在特定地区生成建筑，以及在特定地点生成指定数量的 Mass Battle Frame 单位。

## 插件定位：服务于 Mass Battle 的大规模战斗插件

MassBattleEditorMCP 的作用，是在 Mass Battle 工作流里把“战术层素材和配置转译”做成可调用、可回读、可批量执行的机制。它服务于单位创建、配置表转译、特效批处理转译，以及动画、材质、Mesh、FX 等表现链路转译。

开发者不必再把大量时间花在逐个单位、逐个特效的手工适配上，而是能更快确认规则是否符合既定策略目标。

## 现在可用的核心能力

插件以“先读、再创造或并集写入、必要时显式删除、改后可回读”为默认节奏，强调可重复和可追溯。
你可以用它完成单位表现与数值的差异化改动，也可以快速把非批处理素材适配到可扩展的批处理系统。

## 使用入口

在线文档：`https://github.com/MassBattle/MassBattleEditorMCP`
本地文档入口：`Document/index.html`（`Document` worktree / `Document` 分支）

## AI Skills

仓库内置可给其他 AI 直接使用的 Codex skills，位置在 `skills/`：

- `skills/massbattle-effect-mcp` 介绍 Batch FX 兼容性检查、Mesh 烘焙、渲染器配置和本地挂接。
- `skills/massbattle-instant-damage-fx` 介绍由 Agent 直接结算的攻击和一次性 Burst FX。
- `skills/massbattle-projectile-authoring` 介绍由 Projectile 管理的飞行、碰撞、伤害、生命周期和飞行 FX。
- `skills/massbattle-unit-authoring`：从当前选择、SkeletalMesh 或带 Socket 武器的 Actor 蓝图组合体创建、编辑单位，并把已经验证的直接攻击或抛体配置接入单位数组。

这些 Skill 对 Niagara 批处理只有一个定义：

`BatchE([C0, C1, ..., Cn]) == [E(C0), E(C1), ..., E(Cn)]`

原特效的视觉图仍然是原特效；转译只把“逐单位生成并传 Transform”改成消费 MassBattleFrame 的 Burst NDC 或 Attached 数组输入。GPU Sim、对象池、复制模板、修改 Renderer CDO 或只填写 `SubType` 都不等于完成批处理转译。即时伤害与抛体伤害只是玩法归属不同，两者使用同一套 Niagara 转译定义。

安装到本机 Codex：

```powershell
Copy-Item -Recurse -Force .\skills\massbattle-unit-authoring $env:USERPROFILE\.codex\skills\
Copy-Item -Recurse -Force .\skills\massbattle-effect-mcp $env:USERPROFILE\.codex\skills\
Copy-Item -Recurse -Force .\skills\massbattle-instant-damage-fx $env:USERPROFILE\.codex\skills\
Copy-Item -Recurse -Force .\skills\massbattle-projectile-authoring $env:USERPROFILE\.codex\skills\
```

如果设置了 `CODEX_HOME`，则复制到 `$env:CODEX_HOME\skills\`。
MCP 是编辑器工具接口，skill 只描述如何组合这些工具，不把 workflow 写成一个大按钮。

### Codex MCP Server 安装

MassBattleEditorMCP 的 Codex 入口由两层组成：

1. UE 编辑器插件内的本地 TCP bridge：默认监听 `127.0.0.1:55258`。
2. `Resources/Python/MassBattleMcpServer.py`：STDIO MCP server，把 Codex tool call 转发给 UE bridge。

安装到 Codex：

```powershell
.\Scripts\Install-CodexMassBattleMCP.ps1
```

快速检查安装和 UE bridge：

```powershell
.\Scripts\QuickStart-CodexMassBattleMCP.ps1
```

安装后需要重启 Codex 或新开会话；UE 编辑器也需要加载本插件，bridge 才会开始监听。
安装成功后应能看到 `massbattle-editor-mcp`，并可调用 `unit_get`、`unit_create`、`projectile_get`、`projectile_write`、`projectile_validate`、`editor_apply_create_vat_unit_from_selection`、`effect_asset_read_summary` 等原语工具。

单位制作的默认 AI 入口应对应官方 `/MassBattle/Core/MassBattleTools` 的 DoAll 按钮：一次 apply 调用完成 mesh、material、VAT texture、renderer、unit config 的创建或刷新。非 selection 入口要求完整 canonical 输入，并会在写任何资产前先 validate；缺字段、旧别名、静态兜底或未覆盖旧生成 mesh 都直接失败。plan/validate 工具保留给诊断和 dry-run，不是正常制作流程的必经步骤。

### 从任务找到命令

重新构建 UE 插件后重启 Python 服务，保留服务同目录下的 Python 模块和 `massbattle_aliases.json`。UE 5.6 可直接使用这套桥接，无需额外的引擎 MCP。以当前编辑器注册的命令和参数为准。

- 调用 `command_search(query="给角色烘焙披风并确认碰撞")`，查看匹配理由、`missing` 和 `followUp`，用 `command_describe` 核实参数。支持中英文、命令名和字段路径。重开编辑器后可传 `refresh=true`。
- 用 `Creator.BakeComposite` 传入 `template` 和 `clipSource`，加 `flags={"dryRun":true}` 预检。单网格用 `Creator.BakeStandard`，指定 `attPath`、`assetName`、`generatePath`，可选 `configPaths`、`modes`、`screenSizes`。核对计划目标和未知项，获准写入时保留原参数并传回 `revision`。
- 生成后检查 `data.assets`，将输出 AgentConfig 或 Renderer 路径作为 `asset` 调用 `Bake.Inspect`。按需选择 `requireCloth`、`requireRagdoll`、`requireQuery`，用 `details=true` 展开动画，用 `crc=true` 核对贴图哈希。`Bake.Validate` 可报告阻断项。材质编译中和运行时未观测都需另行确认。
- 追加片段先查 `MeshPrep.GetAnimSets`，再用 `MeshPrep.PatchAnimSets` 预检。传入 `asset` 和 `edits=[{"op":"add","set":"Default","bucket":"other","clipPath":"/Game/Anim/Swing.Swing"}]`，替换成实际套名和片段路径。省略的分组保持原值。
- 查命中骨骼用 `Spatial.Query`，指定 `bones=true`、`agent`、`boneShape`、`shape`，用 `Sim.BodyPoses` 核对同一角色同一逻辑帧的姿态。查蓝图节点引脚可用 `Blueprint.DescribeTraceNode`，传入 `{"node":"TraceAgentBones","shape":"CapsuleSweep","target":"Agent"}`，实体扫掠用 `TraceEntity`。
- 在 TestMap_MoveBenchmark 预检 `MoveBench.Run`，获准运行后保存 `runId`，轮询 `MoveBench.Status` 至 `terminal=true`，调用 `MoveBench.Cancel` 后也要跟进。重同步进度与哈希验证见 `Debugger.GetState` 的 `data.recovery`。查 `Debugger.Capture` 状态用 `action=status` 和捕获 `id`，获准开始捕获时传入 `action=start` 和 `agent` 句柄。
- `recipe_run(recipe_id="session.pause_step_resume")` 默认预览。获准执行时指定 `world_path` 和 `execute=true`。失败后已完成的步骤不会回滚。
- 写操作指定唯一的 `request_id`。断线时先查 `operation_status(request_id)`。命令返回后异步工作可能仍在进行。

### 通用命令桥

注册表提供以下基础操作。

- `command_list(panel?, contains?)`：列出全部命令及参数。
- `command_describe(command_id)`：单条命令的完整参数契约。
- `command_invoke(command_id, args?, flags?, request_id?, background?)`：默认执行命令并返回 `{success, ok, code, message, outputs, data}`；`flags` 支持 `dryRun`、`confirm` 与 `presentation`。

长时间运行的 `Creator.BakeStandard` 和 `Creator.BakeComposite` 可使用后台提交。下面以复合烘焙预检为例，请替换为实际包路径，每次新调用都要事先选好唯一 ID。

```python
command_invoke("Creator.BakeComposite", {"template": "/Game/Test/Assembly", "clipSource": "/Game/Test/ATT"},
               flags={"dryRun": True}, request_id="cape-plan-17", background=True)
operation_status("cape-plan-17")
```

`Pending` 仅表示已排队。游戏线程可能仍在忙，等待时只轮询 `operation_status`。查看最新阶段 `stage`、UTC 更新时间 `updatedAt` 和最多 128 个已观察到保存的包 `savedPackages`，超出时 `savedPackagesTruncated` 为真。收到 `Finished` 后检查 `result.success` 和 `result.data.plan` 或 `result.data.assets`，失败时也要检查部分产物。编辑器在内存保留最近 64 条回执，拒绝重复提交保留中的 ID。断线不会取消烘焙。若结果未知或已省略，请直接回读目标资产，切勿盲目重发写请求。

`presentation` 决定命令执行时编辑器"看得见什么"，与 `confirm` 正交：`silent` 抑制弹窗、进度窗、页签/选中/焦点变化与通知（命令照常执行，仍可能阻塞游戏线程）；`show` 保持正常 UI，并在结束后打开受影响的面板、把输出作为面板作用域、同步 Content Browser、弹一条结果通知；`normal` 是编辑器原本的行为，也是默认值。模型住在面板里的命令在面板关闭时对 `silent` 返回 `NeedsPanel`。整台 server 的默认值可用环境变量 `MASSBATTLE_MCP_PRESENTATION=silent|normal|show` 设置，逐次调用的 `presentation` 覆盖它。

运行时命令族（`Sim.*`、`Spatial.Query`、`Spawn.Batch`、`Damage.Apply`、`Debuff.List`、`Anim.*`、`Recipes.*`）与配置命令族（`Config.*`）因此不需要第二套手写 API；注册表新增命令后这里立即出现。契约见 MassBattle 插件的 `Docs/Design/SimCommandSurface.md` 与 `Docs/Design/ConfigCommandSurface.md`。

注意：`FFxConfig.AgentBehaviorState` 使用的是 `EAgentBehaviorState`，可写值包括 `None`、`Appearing`、`Sleeping`、`Patrolling`、`Attacking`、`Hit`、`Dying`。受击 FX 应写 `Hit`，不要把运行时 flag 名 `BeingHit` 写进这个字段。

## MCP 功能清单

| 分类 | MCP 工具 | 状态 | 用途 |
| --- | --- | :---: | --- |
| 连接与诊断 | `massbattle_ping` | 可用 | 确认 Codex MCP server 能连接 UE 编辑器 bridge。 |
| 连接与诊断 | `unit_get_api_status` | 可用 | 读取 Unit MCP 能力表。 |
| 连接与诊断 | `effect_asset_get_api_status` | 可用 | 读取通用 Effect Asset MCP 能力表。 |
| 连接与诊断 | `batch_fx_get_api_status` | 可用 | 列出当前编辑器的 Batch FX 命令、参数、缺失项和图编辑限制。 |
| 连接与诊断 | `projectile_get_api_status` | 可用 | 读取 Projectile DataAsset 的 CRUD、Schema 与验证能力。 |
| 通用命令桥 | `command_search` | 可用 | 按意图检索命令、字段、工具和配方。 |
| 通用命令桥 | `operation_status` | 可用 | 查询请求回执。 |
| 通用命令桥 | `recipe_run` | 默认预览 | 预览或执行已审核的仿真配方。 |
| 通用命令桥 | `command_list` | 可用 | 列出 MassBattle 编辑器命令注册表（含 `Sim.*` / `Config.*`）及参数。 |
| 通用命令桥 | `command_describe` | 可用 | 读取单条命令的完整参数契约。 |
| 通用命令桥 | `command_invoke` | 可用 | 执行命令并返回 `{success, ok, code, message, outputs, data}`；支持 dry-run、confirm 与 presentation（silent / normal / show）。 |
| Unit MCP | `unit_list` | 可用 | 列出 `MassBattleAgentConfigDataAsset` 单位配置资产。 |
| Unit MCP | `unit_get` | 可用 | 读取一个单位配置，支持 simple/full 视图和默认过滤。 |
| Unit MCP | `unit_get_schema` | 可用 | 读取单位可编辑字段、类型、角色和 tooltip。 |
| Unit MCP | `unit_export` | 可用 | 导出紧凑单位数值表，支持给平衡分析或批量复核使用。 |
| Unit MCP | `unit_find_assets` | 可用 | 按单位制作场景查找 SkeletalMesh、Renderer、Niagara 等候选资产。 |
| Unit MCP | `unit_create` | 可用 | 创建新单位；未指定模板时使用默认单位模板，可带初始单位数据。 |
| Unit MCP | `unit_write` | 可用 | 对已有单位按源码字段名并集写入局部 JSON，省略字段保持不变。 |
| Unit MCP | `unit_delete` | 可用 | 显式删除或软删除单位；默认 dry-run。 |
| Projectile MCP | `projectile_list` | 可用 | 在指定根目录列出 `MassBattleProjectileConfigDataAsset`。 |
| Projectile MCP | `projectile_query` | 可用 | 按路径或名称查询抛体配置。 |
| Projectile MCP | `projectile_get` | 可用 | 以 active-only 或完整源码对齐视图读取一个抛体。 |
| Projectile MCP | `projectile_get_schema` | 可用 | 读取抛体字段、枚举、编辑条件和写入规则。 |
| Projectile MCP | `projectile_create` | 可用 | 从类默认值或已有模板创建抛体；创建前先在瞬态副本上验证。 |
| Projectile MCP | `projectile_write` | 可用 | 对抛体并集写入局部补丁；数组追加/替换必须显式声明，写前验证。 |
| Projectile MCP | `projectile_validate` | 可用 | 验证运动、伤害归属、触发条件、生命周期 FX、关联单位与重复爆炸。 |
| Projectile MCP | `projectile_delete` | 可用 | 规划或执行受保护的软/硬删除；默认 dry-run。 |
| Style MCP | `style_summarize_units` | 可用 | 按风格、单位族、路径类别汇总单位资产。 |
| Style MCP | `style_plan_organize_units` | 可用 | 生成按默认风格整理单位目录的计划，不直接移动资产。 |
| Unit Editor MCP | `editor_get_status` | 可用 | 读取单位编辑工作流能力。 |
| Unit Editor MCP | `editor_list_profiles` | 可用 | 列出风格 profile 和 authoring recipe。 |
| Unit Editor MCP | `editor_get_profile` | 可用 | 读取指定 profile 或 recipe。 |
| Unit Editor MCP | `editor_plan_create_vat_unit` | 诊断 | 预览 DoAll 等价 VAT 单位计划；严格执行仍要求完整 canonical 输入。 |
| Unit Editor MCP | `editor_apply_create_vat_unit` | 可用 | 非 selection 的主生成入口，等价 DoAll；先验证完整 canonical 输入，再执行网格转换、VAT 材质创建、VAT 烘焙、Renderer 复制、单位配置创建或合并。 |
| Unit Editor MCP | `editor_plan_create_vat_unit_from_selection` | 诊断 | 从当前编辑器选择或 `selected_assets` 推导 DoAll spec，并返回可审查计划。 |
| Unit Editor MCP | `editor_apply_create_vat_unit_from_selection` | 可用 | AI 使用的“获取当前，生成”一键主入口。 |
| Unit Editor MCP | `editor_inspect_actor_assembly` | 可用 | 无写入检查 Actor 的模块化骨骼/静态组件、有效材质、Socket 变换和武器绑定骨骼。 |
| Unit Editor MCP | `editor_inspect_vat_animation` | 可用 | 检查蒙皮权重、顶点/骨骼运动、VAT 查询 UV、材质开关与贴图，以及标准士兵动画配置。 |
| Unit Editor MCP | `editor_plan_create_vat_unit_from_actor` | 诊断 | 验证 Actor 组件/武器覆盖配方，预览持久化组合 SkeletalMesh 与严格 VAT 单位计划。 |
| Unit Editor MCP | `editor_apply_create_vat_unit_from_actor` | 可用 | 把 Actor 与刚性绑定的静态武器组合为可动画的持久化 SkeletalMesh，再执行严格的 DoAll 等价 VAT 工作流。 |
| Unit Editor MCP | `editor_plan_organize_unit_assets` | 可用 | 计划把一个单位和关联生成资产移动到风格化目录。 |
| Unit Editor MCP | `editor_apply_organize_unit_assets` | 可用 | 应用已审核的单位资产整理计划；默认可 dry-run。 |
| Effect Asset MCP | `effect_asset_query` | 可用 | 按 `query/root/classes/limit` 查找 Niagara、Cascade、Blueprint、Material、Texture、Sound 等视觉相关资产。 |
| Effect Asset MCP | `effect_asset_read_summary` | 可用 | 读取未知类型特效资产摘要；返回依赖、引用和缺失项目依赖信息。 |
| Effect Asset MCP | `effect_asset_export_text` | 可用 | 导出确定性文本，供 AI 精读和复核。 |
| Effect Asset MCP | `effect_asset_soft_delete` | 可用 | 规划把未引用资产软移动到 `_Trash`；运行态移动默认阻止，需显式 force。 |
| Effect Asset MCP | `effect_duplicate_asset` | 可用 | 加法复制资产，不删除或覆盖源资产。 |
| Batch FX MCP | `batch_fx_inspect` | 只读 | 检查 Niagara System。查模板资格传 `purpose="colliderBakeTemplate"`，查合批 Mesh 能否挂载传 `purpose="meshAttachments"`。按 `data.status`、`data.blockers` 和 `data.nextStep` 判断该用途，`Pending` 时等待编译后重查。当前命令不接受 `purpose` 时，读取 `data.compatibility` 中对应用途的结果。 |
| Batch FX MCP | `batch_fx_read_renderer_defaults` | 只读 | 按蓝图路径或生成类路径读取 `AMassBattleFxRenderer` 默认值。 |
| Batch FX MCP | `batch_fx_set_renderer_defaults` | 默认预览 | 只修改明确传入的字段。应用时传 `save_assets=false` 只改内存。 |
| Batch FX MCP | `batch_fx_bake_mesh` | 默认预览 | 在尚未使用的 `/Game/` 路径编译并保存新的 Mesh 特效。 |

制作新的挂接特效时，先检查 `/MassBattle/Core/Templates/NS_FxRendererTemplate` 的 `data.compatibility.colliderBakeTemplate`。用 `batch_fx_bake_mesh(output="/Game/FX/NS_Marker", mesh="/Game/FX/SM_Marker")` 预览，可选传 `material` 和 `template`。获准写入后执行烘焙，检查输出系统的 `meshAttachments`，再配置渲染器蓝图的 `niagara_system_path` 和 `mesh_attachments=true`。检查 `data.saved` 并回读默认值。对应的通用命令为 `BatchFX.Inspect`、`BatchFX.ReadRenderer`、`BatchFX.ConfigureRenderer` 和 `ColliderFX.Bake`。直接调用通用命令预览时要显式传 `flags={"dryRun":true}`。

将返回的 `data.classPath` 赋给 `RendererClass`。运行时按类创建和共享渲染器，`SubType` 仅作标签。Projectile 在命中 Agent 并结束飞行时，可通过 `ProjectileSpawn.OnHitMesh.Source` 选择 `Inline` 使用 Visualize，或选择 `AttachedFx` 转移唯一匹配的本地 OnBirth 挂接 FX，后者需设 `bLockstepNetworked=false`。详见 [effect skill](skills/massbattle-effect-mcp/SKILL.md)。模板烘焙无法证明任意源特效已经完成保真转译。

直接攻击与抛体攻击不能同时拥有同一份伤害。常规抛体攻击应关闭 Agent 的命中时刻伤害，由 Projectile DataAsset 负责飞行、碰撞、伤害和生命周期。`projectile_validate` 还会拒绝完全相同且已启用的 `OnHit.SpawnFx` 与 `OnRemoval.SpawnFx`，因为两者可能在同一个模拟 Tick 执行并生成两次完整爆炸。

### 从 Actor 生成完整 VAT 单位

`editor_apply_create_vat_unit_from_actor` 是把 Actor 蓝图转换为完整 MassBattle 单位的公开一键入口。它接收 `actor_class` 和可选的逐组件 override。源 Actor 类与 `MassBattleFrame` 资产只作为只读输入，整个流程不会修改它们。

实现调用链如下：

1. [`Resources/Python/MassBattleMcpServer.py`](Resources/Python/MassBattleMcpServer.py) 向 MCP 客户端公开 `editor_apply_create_vat_unit_from_actor`。
2. [`MassBattleMCPBridge.cpp`](Source/MassBattleEditorMCP/Private/MassBattleMCPBridge.cpp) 或 [`MassBattleEditorMCPCommandlet.cpp`](Source/MassBattleEditorMCP/Private/MassBattleEditorMCPCommandlet.cpp) 在 Unreal Editor 内分发请求。
3. [`MassBattleActorUnitEditorMCPApi.cpp`](Source/MassBattleEditorMCP/Private/MassBattleActorUnitEditorMCPApi.cpp) 生成并检查蓝图实例、应用组件 override、保存持久化组合 SkeletalMesh，并补齐 Actor 制作默认值。
4. [`MassBattleUnitEditorMCPApi.cpp`](Source/MassBattleEditorMCP/Private/MassBattleUnitEditorMCPApi.cpp) 执行严格的单位制作流程，创建或刷新 StaticMesh、材质实例、VAT 数据与纹理、Renderer 蓝图和 AgentConfig。

VAT 单位创建会先使用发现到的原始贴图；如果基于文件名的贴图发现漏掉源材质贴图，Editor MCP 可以在创建 VAT 材质实例前从源 SkeletalMesh 材质继承常见贴图参数和 used textures。`defaulted_original_textures_from_source_material` warning 是复核项，需要检查生成材质依赖是否指向预期贴图。

模块化 SkeletalMesh 组件通过持久化编辑器 `MeshDescription` 合并。武器等可见 StaticMesh 附件会复制到根骨架的**参考姿势模型空间**，并刚性绑定到 Socket 解析出的骨骼。附件变换为 `ComponentRelative * SocketLocal * ReferenceBoneToRoot`。不能把动画求值姿势下的 Socket 变换烘进源顶点，否则后续骨骼蒙皮还会再次应用同一段骨骼动画。`editor_inspect_actor_assembly` 提供表示生成姿势的 `relative_to_root`，以及实际用于组合的 `reference_pose_relative_to_root`。源材质槽保持不变，其纹理表达式与包依赖用于填充生成的 VAT 材质输入。

Actor 制作未传 `animations` 时，默认使用 `/Game/Unit/Action/Solider` 下的 10 个标准动画：Idle、Move、Appear、Attack、Hit 和 Death A-E。默认模式为可配置的 30 Hz BoneMode、四骨骼影响和动画混合等级 2；Winyunq 等项目可以显式改用 24 Hz，而不改变插件默认值。源动画关键帧会先重采样到配置的 VAT 采样率，再交给官方 AnimToTexture 烘焙；生成的材质实例同时保存全局层和 VAT 层的静态开关，包括 `UseVAT`、`BoneMode`、VAT UV 通道、骨骼影响数量和混合开关。

严格的非 selection VAT create 需要这些 canonical 字段：`skeletal_mesh`、`unit_name`、`target_package_path`、`parent_material`、`source_renderer_class`、`niagara_system`、`vat_sample_rate`、`animations`。Actor wrapper 会在进入严格流程前补齐文档约定的动画、采样率和 LOD 默认值。刷新已有单位使用 `target_unit`；新建单位还必须提供 `template_unit`、`target_unit_package_path`、`subtype`。刷新已生成资产时应传 `overwrite_existing=true` 和 `refresh_materials=true`，否则旧 StaticMesh 会阻止执行，避免静默复用白材质或无动画资产。

VAT 单位的 MassBattleTools DoAll 对应关系：

1. `FillTex`、`FillLod`、`FillAnim` 解析贴图、LOD 设置和动画数组。
2. `CreateStaticMeshAndMat` 转换 SkeletalMesh，并创建 VAT 材质实例。
3. `CreateVATTextures` 创建或更新 AnimToTexture DataAsset，烘焙 VAT 贴图，写入 AnimDataTex，并更新材质实例。
4. `CreateDataAsset` 把 `Visualize`、`LODShared`、`AnimShared` 和运行时采样率默认值写入单位配置。
5. `CreateRenderer` 复制或更新 renderer 蓝图默认值。

apply 调用会先执行 validate，失败时不写资产。plan/validate 调用只是把这些步骤暴露出来供复核；普通 AI 命令应一次性提供完整 spec。

## 默认风格与可选模板工作流

默认风格 profile 位于 `Resources/UnitManagementStyles/default.massbattle_unit_style.json`。
它不是运行时功能，而是给 AI 和 MCP 工具使用的制作上下文：扫描根目录、单位组织规则、单位 authoring 默认值，以及批处理 FX 模板。
`unit_create` 未传 `template_unit` 时，会读取 `authoring_defaults.default_unit_template` 作为默认单位模板；项目应在使用前配置这个路径。

下面的模板工作流要求服务提供对应的图编辑操作。制作新的 Mesh 挂接特效时，请使用上方专用的 Batch FX 工具。创建变体时保留原资产。

可选模板流程是：

1. 用 `editor_get_profile` 读取 `style/default`。
2. 从 `batch_fx_templates` 选择最接近目标的模板，例如 `mesh_burst_hit`、`sprite_explosion_burst`、`projectile_muzzle_burst`。
3. 用 `effect_duplicate_asset` 复制模板 Niagara 和 renderer Blueprint。
4. 用 `niagara_set_emitter_enabled` / `niagara_delete` 关闭不需要的 emitter。
5. 用 `niagara_merge_write` 写 renderer、emitter data、bounds 等 UObject 属性。
6. 用 `niagara_set_module_pin` 微调模块输入 pin，例如 Lifetime、Scale、Spawn Count 或随机范围。
7. 用 `batch_fx_set_renderer_defaults` 预览渲染器蓝图修改，确认后传 `dry_run=false` 应用并回读保存结果。
8. 用 `unit_write` 把 `FFxConfig.RendererClass` 指向返回的生成类路径。

这个模式的产物应明确标记为“优化复刻/近似版本”，不能在保真转译验收数量中计数。
