// Copyright (c) 2025-2026 Winyunq. All rights reserved.
/**
 * @file MassBattleNiagaraMCPApi.h
 * @brief Inspect and edit Niagara systems for MassBattle batch effect conversion.
 * @details 以 UE 5.8 的 Niagara 编辑器能力为完整功能基线，读取系统、发射器、渲染器、模块引脚和脚本图，再通过显式属性写入、堆栈输入与图编辑把现有效果接入 MassBattle 批处理。
 * 改造过程使用源系统与目标系统的语义比较、图连接证据和编译诊断检查保留结果；写入和删除分别使用各自的公开工具。各函数说明其选择器、操作 JSON、保存行为及返回报告。
 */
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleNiagaraMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleNiagaraMCPApi, Log, All);

/**
 * @brief Inspect, compare and edit Niagara systems on Unreal Engine 5.8 or later / 在 Unreal Engine 5.8 及以上检查、比较和编辑 Niagara 系统。
 * @details Niagara groups an effect into systems and emitters. Modules run in the emitter's script stages and parameter values drive them. Renderers determine how the simulated particles are displayed. This API exposes both the properties and the graph connections used to author that data. / Niagara 用系统和发射器组织特效。模块在发射器的脚本阶段运行，由参数驱动。渲染器决定模拟出的粒子如何显示。本 API 可以读取这些属性及图中的具体连线。
 *
 * @ProductDocument
 * @par Reading before editing / 编辑前先读位置
 * Start with niagara_read_summary to identify the emitter, renderers and exposed parameters. Use niagara_read_graph or niagara_read_module to get stable node or pin identifiers. niagara_merge_write changes selected reflected properties, while niagara_apply_graph_edit applies explicit changes to graph structure and stack inputs. / 先用 niagara_read_summary 找到发射器、渲染器与公开参数，再用 niagara_read_graph 或 niagara_read_module 定位节点和引脚。niagara_merge_write 用来写反射属性，niagara_apply_graph_edit 用来操作图结构和堆栈输入。
 * @par Checking a copy or adaptation / 检查复制和转换
 * Use niagara_compare_systems to check what a copy preserves. exact compares a duplicate and translation checks the retained structure under an explicit adaptation policy. Compile readiness is a separate check, and the editing report records compilation before the caller proceeds with the saved result. / 用 niagara_compare_systems 检查副本保留了哪些内容。exact 用于副本，translation 依据明确的适配规则检查保留结构。编译就绪是单独的检查，编辑报告会记录编译结果，供调用方确认保存后的结果。
 */
UCLASS()
class MASSBATTLEEDITORMCP_API UMassBattleNiagaraMCPApi : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * @brief niagara_get_api_status Checks the available Niagara inspection and editing tools / 查询当前可用的 Niagara 检查和编辑工具。
	 * @details The bridge can be reachable on 5.6 and 5.7 while this API's editor implementation is unavailable. Check Niagara capability separately before sending a graph request. / 5.6 和 5.7 的桥接可以连上，但这组 Niagara 编辑接口要求 5.8。准备发图编辑请求时，需要单独确认这组能力。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Call without arguments to check availability before editing. The Niagara tools are available in Unreal Engine 5.8 and later. / 无需传参。编辑前用它检查可用性，这组 Niagara 工具要求 Unreal Engine 5.8 或更高版本。
	 *
	 * @return The API version, tool list and parameter names. / 返回 API 版本、工具列表和参数名。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraGetApiStatus();

	/**
	 * @brief niagara_query Finds Niagara systems by name or asset path / 按名称或路径查找 Niagara 系统。
	 * @details The narrower query fixes the asset class to NiagaraSystem. The general effect asset query is useful when a search also needs materials or other effect dependencies. / 这里把检索类型固定成 NiagaraSystem。若同一轮还要查材质等依赖，可以用通用特效资产检索覆盖。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use query.root to select a content branch, query.query for a name or path fragment, and query.limit to cap the systems returned. / 用 query.root 指定内容目录，query.query 匹配名称或路径片段，query.limit 限制返回多少个系统。
	 *
	 * @param[in] QueryJson MCP query. Set query, root or path, and limit. / MCP 的 query，设置 query、root 或 path 以及 limit。
	 * @return System names and paths, matched before the limit and returned after it. / 返回系统名称和路径，matched 为总匹配数，returned 为实际返回数。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraQuery(const FString& QueryJson);

	/**
	 * @brief niagara_read_summary Reads a Niagara system's emitters, renderers and parameters / 查看 Niagara 系统的发射器、渲染器和参数。
	 * @details A first inspection needs the emitter, renderers and User parameters to choose which layer to examine. It can get those names without pulling all reflected property and graph data. / 初次排查要先知道哪一层发射器和渲染器对应效果，再查有哪些 User 参数能调整。摘要先给这些名称，节省读取整张图和全部反射属性。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path to see emitters, renderers and exposed parameters. Set options.include_modules=true when choosing which call nodes to inspect next. / 填写 system_path 查看发射器、渲染器和公开参数。还需了解模块概况时，开启 options.include_modules，再选择要深入检查的节点。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] OptionsJson MCP options. include_modules adds function-call module summaries. / MCP 的 options，include_modules 增加函数调用模块摘要。
	 * @return The system summary and requested module information. / 返回系统摘要和所请求的模块信息。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraReadSummary(const FString& SystemPath, const FString& OptionsJson);

	/**
	 * @brief niagara_read_module Reads a Niagara module and its pins / 读取 Niagara 模块与引脚。
	 * @details The same module asset can be called several times, each with its own input values. This view resolves one call node so a pin edit addresses that instance. / 同一模块资产可以被多次调用，各次输入值不同。这个入口读取一个调用节点，方便改的是指定实例的引脚。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path and select a particular instance with selector.node_guid or the emitter and module name. Use the returned pins when setting defaults or locating graph links. / 填写 system_path，用 selector.node_guid 或发射器和模块名定位具体实例。返回的引脚可用于修改默认值或查看连线。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] SelectorJson MCP selector. Select emitter, module or function_name, node_guid, or module_index. / MCP 的 selector，可按 emitter、module 或 function_name、node_guid 或 module_index 选中节点。
	 * @return The matching module and pins, or an error if no node matches. / 返回模块及引脚，找不到匹配节点时返回错误。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraReadModule(const FString& SystemPath, const FString& SelectorJson);

	/**
	 * @brief niagara_read_graph Reads Niagara graph topology with stable node and pin identifiers / 读取 Niagara 图结构及稳定的节点和引脚标识。
	 * @details A module list cannot tell whether a value reaches its consumer. The graph view returns actual edges and the IDs needed to trace or rewire those connections. / 模块都在也不代表值能传到使用者。读图能取到实际边和端点 ID，用来追数据流或精确改接。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass a system or NiagaraScript path. Use selector.scope, emitter and usage to narrow the stages. Request node, pin, stack-input or compile data as needed for the edit. / 填写系统或 NiagaraScript 的路径。用 selector.scope、emitter 和 usage 缩小阶段。按编辑需要选择节点、引脚、堆栈输入和编译数据。
	 *
	 * @param[in] SystemPath MCP system_path. NiagaraSystem or supported NiagaraScript object path. / MCP 的 system_path，填写 Niagara 系统或受支持的 Niagara 脚本对象路径。
	 * @param[in] SelectorJson MCP selector. Set graph scope and include_nodes, include_pins, include_stack_inputs, include_compile_state, or max_nodes. / MCP 的 selector，设置图范围及 include_nodes、include_pins、include_stack_inputs、include_compile_state 或 max_nodes。
	 * @return The selected graphs, node and pin details, links, and requested compile information. / 返回所选图、节点和引脚详情、连线及所请求的编译信息。
	 *
	 * @par Selecting a script stage / 如何定位脚本阶段
	 * To inspect one emitter's particle-spawn stage, set scope=emitter, emitter to its name, and script_usage=ParticleSpawnScript. The resulting node and pin IDs can identify the endpoints of a later edit. / 查看指定发射器的粒子生成阶段时，将 scope 设为 emitter，emitter 填发射器名称，script_usage 设为 ParticleSpawnScript。返回的节点和引脚 ID 可用于后续定位编辑端点。
	 *
	 * @par Inspect which stages connect a system or emitter / 读取系统或发射器的图
	 * Give a NiagaraSystem object path in system_path. selector.scope, selector.emitter and selector.usage narrow the graph stages. Request include_stack_inputs for the effective module input values. include_nodes, include_pins and max_nodes control the graph detail returned. / system_path 填 NiagaraSystem 对象路径。用 selector.scope、selector.emitter 和 selector.usage 缩小到目标阶段。要看模块实际使用的输入时，开启 include_stack_inputs，图节点和引脚的详细程度可用 include_nodes、include_pins、max_nodes 控制。
	 *
	 * @par Inspect how a reusable script works / 读取独立脚本资产的图
	 * Give a NiagaraScript object path in system_path to inspect its own nodes and links, for instance when checking how a reusable module calculates a value. Effective stack inputs belong to a system instance, so this result has stack_inputs_available=false. / system_path 填 NiagaraScript 对象路径，可读取这个脚本自己的节点与连线，例如追查可复用模块怎样算出一个值。生效的堆栈输入来自系统实例，因此此处返回 stack_inputs_available=false。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraReadGraph(const FString& SystemPath, const FString& SelectorJson);

	/**
	 * @brief niagara_compare_systems Compares the content of a reference and a target Niagara system / 比较参考和目标 Niagara 系统的内容。
	 * @details A duplicate should preserve its source, while a translation deliberately changes selected parts. Comparison modes use those different expectations when identifying unexpected loss. / 原样复制应保留源内容，适配则允许计划内的改变。两种对比模式按不同的保留目标找意外丢失的内容。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass source_system_path and target_system_path. Select options.mode=exact for a duplicate or translation for an adaptation. Check the structural differences and compilation report. / 填写 source_system_path 和 target_system_path。复制校验选 options.mode=exact，适配校验选 translation，再查看结构差异和编译结果。
	 *
	 * @param[in] SourceSystemPath MCP source_system_path. Source system to use as the reference. / MCP 的 source_system_path，填写参考系统。
	 * @param[in] TargetSystemPath MCP target_system_path. A different system to compare. / MCP 的 target_system_path，填写另一个待比较系统。
	 * @param[in] OptionsJson MCP options. Choose exact or translation with mode and set require_ready_to_run, require_no_compile_errors, or require_no_warnings as needed. / MCP 的 options。mode 取 exact 或 translation，并按需设置 require_ready_to_run、require_no_compile_errors 或 require_no_warnings。
	 * @return Preservation findings, emitter and renderer counts, graph link changes and compile readiness. / 返回保留性发现、发射器与渲染器数量、连线变化及编译就绪情况。
	 *
	 * @par Check that a duplicate preserves its source / 逐项核对副本
	 * Set options.mode=exact when the target should match the source. The tool compares source-neutral fingerprints, so owning asset paths can differ while the effect structure is checked for a match. / 目标应当保留原特效时，设 options.mode=exact。工具比较去掉资产自身路径差异的内容指纹，两份资产可位于不同位置，仍能逐项核对特效结构。
	 *
	 * @par Check that an adaptation retains the intended behavior / 核对适配后应保留的行为
	 * Set options.mode=translation when changes such as adding modules are expected. The preservation report identifies missing source structures and unexpected removed links. require_ready_to_run, require_no_compile_errors and require_no_warnings control the separate compile checks. / 预期会有新增模块等改动时，选 options.mode=translation。保留性报告指出源结构缺失以及意外移除的连线。require_ready_to_run、require_no_compile_errors 和 require_no_warnings 控制另外的编译检查。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraCompareSystems(const FString& SourceSystemPath, const FString& TargetSystemPath, const FString& OptionsJson);

	/**
	 * @brief niagara_read_all Reads the reflected properties and function-call modules of a system / 读取系统的反射属性和函数调用模块。
	 * @details A summary locates the relevant emitter or renderer. A reflected patch still needs the exact property name and current value, which this full read supplies. / 摘要能定位发射器和渲染器。准备反射属性补丁时还要确切字段名和原值，这由完整读取提供。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path and use options.max_properties to limit reflected values per object. Find exact property names and current values before a targeted write. / 填写 system_path，用 options.max_properties 控制每个对象返回的反射属性数量。局部写入前用它查属性的实际名称和原值。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] OptionsJson MCP options. Use max_properties to cap the reflected properties per object. / MCP 的 options，max_properties 限制每个对象的反射属性数量。
	 * @return The summary, property data and detailed modules and pins. / 返回摘要、属性数据及模块和引脚详情。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraReadAll(const FString& SystemPath, const FString& OptionsJson);

	/**
	 * @brief niagara_export_text Exports Niagara system structure as comparable text / 将 Niagara 系统结构导出为可比较文本。
	 * @details System changes can span several editing sessions. A deterministic text artifact lets a reviewer compare selected structures across those sessions. / 系统改动可能跨多次编辑。顺序固定的文本为不同会话之间保留了一份可比对的结构快照。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path and choose options.write_file for a disk snapshot. Compare snapshots taken on either side of a conversion. / 填写 system_path，用 options.write_file 决定是否落盘。适配前后分别导出一次，可以对照快照。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] OptionsJson MCP options. Set write_file to save the text to disk. / MCP 的 options，用 write_file 将文本写入文件。
	 * @return Summary, detailed modules and text, with text_path if written. / 返回摘要、模块详情与文本，落盘时带 text_path。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraExportText(const FString& SystemPath, const FString& OptionsJson);

	/**
	 * @brief niagara_merge_write Patches selected properties on a Niagara system, emitter or renderer / 修改 Niagara 系统、发射器或渲染器的选定属性。
	 * @details Changing an existing renderer's reflected setting is a property edit. It can target just that property without rebuilding the stack or replacing the renderer. / 调整已有渲染器的反射设置，只需定位并写入那个属性，堆栈和渲染器对象可以继续沿用。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path and set patch.target to system, emitter_data or renderer. Give property or path and the new value. For several edits, supply patch.patches. / 填写 system_path，将 patch.target 设为 system、emitter_data 或 renderer，并给出 property 或 path 及新值。需要多条时放到 patch.patches。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] PatchJson MCP patch. Supply one object or an array in patches. Each patch supplies target, property or path, and value_text or value. / MCP 的 patch，可传单个对象或 patches 数组。每条填写 target、property 或 path，以及 value_text 或 value。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return Resolved targets, changed values, errors and saved state. / 返回解析目标、前后值、错误与保存状态。
	 *
	 * @par Edit a setting shared by the system / 修改系统级属性
	 * Set patch.target=system and supply a reflected property and its value. This form addresses configuration owned by the Niagara system itself. / 设 patch.target=system，填写系统对象上要写的反射属性和值，用于整个 Niagara 系统拥有的配置。
	 *
	 * @par Edit the simulation settings of one emitter / 修改一个发射器的模拟属性
	 * Set patch.target=emitter_data, supply patch.emitter and give the selected property and value. Use the system summary to identify the emitter before targeting its editable data. / 设 patch.target=emitter_data，填写 patch.emitter 和要改的属性和值。先在系统摘要里确认发射器，再更新它的可编辑数据。
	 *
	 * @par Edit how one renderer draws the emitter / 修改一个渲染器的显示属性
	 * Set patch.target=renderer and supply patch.emitter and the zero-based patch.renderer_index along with the property and value. Use a patches list to apply several targeted reflected-property changes in one call. / 设 patch.target=renderer，填写 patch.emitter、从 0 开始的 patch.renderer_index，以及属性和值。多条反射属性修改可放在 patches 列表中一次提交。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraMergeWrite(const FString& SystemPath, const FString& PatchJson, bool bSaveAssets);

	/**
	 * @brief niagara_set_module_pin Sets the default value of a named module pin / 设置指定模块引脚的默认值。
	 * @details An unlinked input uses a typed default. The pin writer changes that default, whereas feeding it a value from another node is a graph edit. / 未连线输入使用引脚自己的默认值。改这个常量用引脚写入器，从其他节点取值则需要改图。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path, a module selector, pin_name and value_text. Use it for the constant on an unlinked input. To change wiring or bind a stack input, use niagara_apply_graph_edit. / 填写 system_path、模块 selector、pin_name 和 value_text，用于调整未连线输入的常量。需要改线或绑定堆栈输入时用 niagara_apply_graph_edit。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] SelectorJson MCP selector. Identify a node via emitter, module name, node_guid or module_index. Set allow_linked or allow_output only for the intended cases. / MCP 的 selector。用 emitter、模块名、node_guid 或 module_index 定位节点，按需设置 allow_linked 或 allow_output。
	 * @param[in] PinName MCP pin_name. Exact pin name returned by inspection. / MCP 的 pin_name，填写检查结果中的准确引脚名。
	 * @param[in] ValueText MCP value_text. New default in the pin's import format. / MCP 的 value_text，按引脚导入格式填写新默认值。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return Target, before and after defaults, link count and saved state. / 返回目标、默认值前后对比、连接数和保存状态。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraSetModulePin(const FString& SystemPath, const FString& SelectorJson, const FString& PinName, const FString& ValueText, bool bSaveAssets);

	/**
	 * @brief niagara_apply_graph_edit Applies ordered edits to a Niagara graph and checks the result / 按顺序编辑 Niagara 图并检查结果。
	 * @details A conversion may need to insert a node and wire it immediately. The ordered operation list gives later steps access to the node created earlier in the same edit. / 转换时可能刚插入一个节点就要接线。操作列表按顺序执行，使后续步骤能直接引用本次刚插进去的节点。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path and list ordered steps in edit.operations. Select each op from the operation descriptions, then inspect the compile and preservation reports before requesting a save. / 填写 system_path，将有先后顺序的步骤放入 edit.operations。每项按详情里的 op 填字段。检查编译和保留性报告后再保存。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] EditJson MCP edit. Supply operations (or edits), with an op or type and each operation's target fields. Optional validation selects preservation checks. / MCP 的 edit，填写 operations 或 edits，给出 op 或 type 及操作目标字段。validation 可选择保留性检查。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return Step outcomes, compile status, preservation findings and saved state. / 返回各步骤结果、编译状态、保留性发现及保存状态。
	 *
	 * @par Checking a change before committing it / 保存前如何核对
	 * Start from a graph read and use the returned IDs to address the exact node or pin. For a copy you are still checking, leave save_assets false, then inspect the compile output and compare it with the reference system. / 先读取图，用返回的 ID 定位具体节点或引脚。仍在检查副本时，将 save_assets 设为 false，然后查看编译输出并与参考系统对比。
	 *
	 * @par Validation only / 只检查系统
	 * Supply an empty operations list to compile the system and check it without applying graph operations. validation.require_no_warnings rejects compiler warnings. validation.require_ready_to_run checks whether the compiled system is ready to run. / operations 留空列表，编译系统并执行校验。validation.require_no_warnings 要求无编译警告，validation.require_ready_to_run 检查编译后的系统能否运行。
	 *
	 * @par Selecting a graph, node or pin / 定位图、节点和引脚
	 * For insertions, graph.scope and graph.usage select a stage. For an emitter stage supply graph.emitter. Use graph.usage_id or graph.output_node_guid to distinguish multiple stages of the same usage. An existing node is addressed by node_guid. A node inserted earlier in this call is addressed by operation, matching the insert's id. For a pin on that node, supply pin, pin_id or persistent_guid. direction can distinguish input and output pins with the same name. / 插入节点时，用 graph.scope 和 graph.usage 选择阶段，发射器阶段还需 graph.emitter。同一用途有多个阶段时，用 graph.usage_id 或 graph.output_node_guid 区分。已有节点用 node_guid 定位，本次较早插入的节点用 operation 指向插入步骤的 id。用 pin、pin_id 或 persistent_guid 定位引脚，同名的输入与输出可用 direction 区分。
	 *
	 * @par copy_emitter_from_system / 复制发射器（copy_emitter_from_system）
	 * Supply source_system and source_emitter to copy an editable emitter from another system. new_emitter_name sets its name in the destination, which must be unused. The result identifies the new emitter and leaves the source asset intact. / 填写 source_system 和 source_emitter，从另一个系统复制可编辑的发射器。可用 new_emitter_name 指定目标系统中尚未使用的名字。结果包含新发射器信息，源资产保留原样。
	 *
	 * @par add_user_parameter / 添加普通用户参数（add_user_parameter）
	 * Supply name and value_type. Set default to initialise the parameter to a value of that type. For example, name User.Scale, value_type float and default 1 set a scale that the effect caller can later override. A name already assigned to a different type is rejected. / 填写 name 和 value_type，可用 default 设置该类型的初始值。例如 name 为 User.Scale、value_type 为 float、default 为 1，特效调用方就可以覆写这个缩放值。已有同名参数的类型必须一致。
	 *
	 * @par add_user_data_interface / 添加数据接口参数（add_user_data_interface）
	 * Supply name and data_interface_class. Use properties for the interface's reflected settings, such as the channel used by a data-channel reader. The operation sets up the default interface instance. It requires a valid interface class and a matching type if the parameter already exists. / 填写 name 和 data_interface_class，使用 properties 设置数据接口的反射属性，例如数据通道读取器读取的通道。操作会配置默认的数据接口实例。类必须是有效的 Niagara 数据接口，已有同名参数时类型必须一致。
	 *
	 * @par insert_module / 插入现有模块（insert_module）
	 * Supply module_asset and the destination graph. index is a zero-based stack position or -1 to append. suggested_name can set the inserted module's suggested name. Give the insert an id so subsequent operations in this call can address its node. / 填写 module_asset 和目标图。index 为从 0 开始的堆栈位置，传 -1 放到末尾。suggested_name 可指定模块的建议名称。设置 id 后，本次调用中靠后的步骤就可以引用新模块节点。
	 *
	 * @par insert_assignment / 插入变量赋值（insert_assignment）
	 * Choose the destination graph and give a nonempty targets list. For each target use name, value_type and optionally default_value in the Niagara text format for that type. Each variable name may occur once. index is a zero-based stack position or -1 to append. id lets later steps reference the resulting assignment node. / 选择目标图，给出至少一项 targets。每项填写 name 和 value_type，可用 default_value 给出该 Niagara 类型的文本值。每个变量名只出现一次。index 为从 0 开始的堆栈位置，传 -1 放到末尾。设置 id 后，后续步骤可引用新建的赋值节点。
	 *
	 * @par connect_pins / 连接一对引脚（connect_pins）
	 * Supply from for an output pin and to for an input pin in the same graph. replace=true authorises replacing an existing link on to. break_source=true also breaks the output pin's existing links. The graph schema must accept the requested connection. / 用 from 指定输出引脚，用 to 指定同一张图的输入引脚。replace=true 允许替换 to 上已有的连线，break_source=true 还会断开输出引脚原有连线。连线必须符合 Niagara 图的规则。
	 *
	 * @par disconnect_pins / 断开指定的一条连线（disconnect_pins）
	 * Supply from and to to remove the link between those two pins. Other links on the pins remain in place. / 填写 from 和 to，断开这一对引脚之间的连线。两个引脚上的其他连接照常保留。
	 *
	 * @par disconnect_pin / 断开某个引脚的全部连线（disconnect_pin）
	 * Supply pin_ref to clear every link on that pin. / 用 pin_ref 指定引脚，断开该引脚的全部连线。
	 *
	 * @par rewire_pin / 在现有连线中插入节点（rewire_pin）
	 * Supply target for an input with exactly one incoming link, through_input for the inserted node's free input and through_output for its output. All pins must be in the same graph. The source is routed through the new pins. If reconnection fails, the operation restores the original link. / 用 target 指定当前恰有一条连入线的输入引脚，用 through_input 和 through_output 指定插入节点的空闲输入及输出。所有引脚必须在同一图中。原输出经过新节点接到 target，连接失败时恢复原连线。
	 *
	 * @par set_stack_input / 设置一个堆栈输入（set_stack_input）
	 * Identify the module with node. Choose the input with input, or give input_name_stack to descend through a nested dynamic input. Supply a value with one of the value modes below. The result identifies the edited module and input. / 用 node 定位模块，用 input 指定输入名。要进入嵌套的动态输入时，填写 input_name_stack。value 按下方的一种取值方式填写。结果标明修改的是哪个模块、哪个输入。
	 *
	 * @par set_stack_inputs / 一次设置同一模块的多个堆栈输入（set_stack_inputs）
	 * Identify the module once with node. Supply inputs, each with input or input_name_stack and its own value. The report identifies which list entry failed if an input cannot be applied. / 用 node 定位一次模块。inputs 的每项填写 input 或 input_name_stack，再填写该项自己的 value。若某个输入无法写入，报告会指出失败的是列表中的哪一项。
	 *
	 * @par Stack input value modes / 堆栈输入的五种取值方式
	 * Set value.mode to local to write value.literal, value.value, value.value_text or value.enum_name. Use linked_parameter with value.name to read a Niagara parameter. Use hlsl with value.expression on an input that accepts HLSL. Use dynamic_input with value.asset for a Niagara dynamic-input script. Use data_interface with value.properties to set the data interface's reflected properties. / value.mode 为 local 时，用 value.literal、value.value、value.value_text 或 value.enum_name 设置常量或枚举。linked_parameter 用 value.name 读取 Niagara 参数。hlsl 用 value.expression 给支持 HLSL 的输入设置表达式。dynamic_input 用 value.asset 提供 Niagara 动态输入脚本。data_interface 用 value.properties 设置数据接口的反射属性。
	 *
	 * @par set_module_enabled / 启用或禁用堆栈模块（set_module_enabled）
	 * Identify a module with node and set enabled. enable_module and disable_module are equivalent forms with the state implied by the operation name. / 用 node 定位模块并填写 enabled。也可直接使用 enable_module 或 disable_module，由操作名决定开关状态。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraApplyGraphEdit(const FString& SystemPath, const FString& EditJson, bool bSaveAssets);

	/**
	 * @brief niagara_set_emitter_enabled Sets whether the named Niagara emitter is enabled / 设置指定 Niagara 发射器是否启用。
	 * @details To isolate a layer, the caller needs to disable and later restore its emitter. The disable_emitter branch of niagara_delete exposes the same disabled-state change. / 逐层排查需要临时关掉一个发射器，再把它打开。niagara_delete 的 disable_emitter 分支也公开了同一个停用动作。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path and emitter_name, then set enabled=false to pause the layer or true to restore it. / 填写 system_path 和 emitter_name。enabled=false 暂停这一层，true 恢复。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] EmitterName MCP emitter_name. Exact emitter name in the system. / MCP 的 emitter_name，填写系统内准确的发射器名。
	 * @param[in] bEnabled MCP enabled. Desired enabled state. / MCP 的 enabled，填写目标启用状态。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return Previous and current enabled states, changed and saved. / 返回启用状态前后值、changed 和 saved。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraSetEmitterEnabled(const FString& SystemPath, const FString& EmitterName, bool bEnabled, bool bSaveAssets);

	/**
	 * @brief niagara_delete Removes a renderer or user parameter, or disables an emitter / 移除渲染器或用户参数，或禁用发射器。
	 * @details Renderer removal, user-parameter removal and emitter disabling have different effects on what survives. The first two destroy data. The last is a second entry to the emitter's disabled state. / 删渲染器和删用户参数会移除数据。停用发射器保留其配置，且与 niagara_set_emitter_enabled 的关闭用法重复。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * For a renderer pass delete_spec.type=renderer, emitter and renderer_index. For a user parameter use type=user_parameter and name. type=disable_emitter takes emitter. / 移除渲染器时填 delete_spec.type=renderer、emitter 和 renderer_index。移除用户参数时用 type=user_parameter 和 name。type=disable_emitter 需要 emitter。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] DeleteJson MCP delete_spec. Choose type=renderer with emitter and renderer_index, user_parameter with name, or disable_emitter with emitter. / MCP 的 delete_spec。renderer 需 emitter 和 renderer_index，user_parameter 需 name，disable_emitter 需 emitter。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return The selected target, removed or changed status and saved state. / 返回处理目标、removed 或 changed 状态以及保存结果。
	 *
	 * @par Remove one particle display layer / 移除一个渲染器
	 * Set delete_spec.type=renderer and supply emitter and renderer_index. Use this when an emitter should keep simulating but should no longer draw through that renderer. / 设 delete_spec.type=renderer，填写 emitter 和 renderer_index。适合保留发射器模拟，同时取消其中一种显示方式。
	 *
	 * @par Remove a parameter exposed to callers / 移除一个公开参数
	 * Set delete_spec.type=user_parameter and supply name. Use the references from a graph read to decide which inputs must first change to use another value. / 设 delete_spec.type=user_parameter 并填写 name。先从图读取结果查参数的使用位置，就能确定哪些输入需要先改用其他值。
	 *
	 * @par Temporarily stop one particle simulation layer / 停用发射器
	 * Set delete_spec.type=disable_emitter and supply emitter. The emitter stays in the system and can be re-enabled with niagara_set_emitter_enabled. / 设 delete_spec.type=disable_emitter 并填写 emitter。发射器仍保存在系统里，之后可用 niagara_set_emitter_enabled 重新启用。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraDelete(const FString& SystemPath, const FString& DeleteJson, bool bSaveAssets);

	/**
	 * @brief niagara_add_sprite_renderer Adds a sprite renderer to an existing Niagara emitter / 为已有 Niagara 发射器添加精灵渲染器。
	 * @details Particle simulation and display are separate in Niagara. A system can need its first sprite renderer, so this creates the renderer and its material binding before later property edits. / 粒子模拟与显示是分开的。发射器可能还没有用于显示的 Sprite 渲染器，这个入口先创建它和材质绑定，再由属性工具做后续修改。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass system_path, emitter_name and renderer.material. Supply bindings or visibility options when the emitter needs them, then check the compile result. / 填写 system_path、emitter_name 和 renderer.material。按发射器需要补充绑定或可见性配置，最后查看编译结果。
	 *
	 * @param[in] SystemPath MCP system_path. Object path of the Niagara system. / MCP 的 system_path，填写 Niagara 系统对象路径。
	 * @param[in] EmitterName MCP emitter_name. Exact emitter name in the system. / MCP 的 emitter_name，填写系统内准确的发射器名。
	 * @param[in] RendererJson MCP renderer. Supply material and optionally material_user_parameter, enabled_user_parameter, sort_order and renderer_visibility. / MCP 的 renderer。指定 material，并按需设置 material_user_parameter、enabled_user_parameter、sort_order 和 renderer_visibility。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return The new renderer and compilation report, with persistence or target errors. / 返回新渲染器、编译报告和保存结果，目标无效时给出错误。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Niagara")
	static FString MCP_NiagaraAddSpriteRenderer(const FString& SystemPath, const FString& EmitterName, const FString& RendererJson, bool bSaveAssets);
};
