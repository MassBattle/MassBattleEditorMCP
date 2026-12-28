// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleUnitMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleUnitMCPApi, Log, All);

/**
 * @brief Read, create and update MassBattle units and their Source blueprints / 读取、创建和更新 MassBattle 单位及单位源蓝图。
 * @details MassBattle unit assets hold reusable settings for agents, including movement, health, attack and rendering. The MCP tools work on those authored assets in the editor, where a patch can be reviewed against the current values. / MassBattle 单位资产保存移动、生命、攻击和渲染等可复用配置。MCP 在编辑器里操作这些资产，调用者可以先根据当前值检查补丁会改什么。
 *
 * @ProductDocument
 * @par Configuration and source / 单位配置与单位源
 * A unit configuration is the asset consumed by unit setup. A Unit Source is a Blueprint used to author geometry, animation references and unit settings, then export them to a unit configuration. For a Source, unit_get also returns the export path and previous report. Use unit_update_source when the output needs to be refreshed. / 单位配置是初始化单位时使用的资产。单位源蓝图用来制作网格、动画引用和单位设置，再把结果导出为配置。unit_get 读取源蓝图时同时返回导出路径和报告。需要更新导出结果时，用 unit_update_source。
 * @par Reviewing a write / 如何审阅写入
 * Use unit_write to edit fields directly and unit_update_source to export the current BP.
 */
UCLASS()
class MASSBATTLEEDITORMCP_API UMassBattleUnitMCPApi : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * @brief Project an AMassBattleUnitSource Blueprint 1:1 into its exported UMassBattleAgentConfigDataAsset.
	 * @pre Source != nullptr, Source->HasAnyFlags(RF_ClassDefaultObject), Source->UnitData != nullptr, and Source->GetSourceAsset() is a valid UBlueprint*.
	 * @note Makes zero assumptions about Model, ModelSpace, Muzzle, Idle, meshes, or materials; an empty Source Actor exports a valid empty Unit. Downstream FX/extension consumers query sockets as needed.
	 */
	static FString UpdateSource(class AMassBattleUnitSource* Source, bool bSaveAssets, bool bRebakeVAT = true);
	static FString DestroySourceUnit(class AMassBattleUnitSource* Source);

	/**
	 * @brief unit_list Lists unit configurations in content folders / 列出内容目录下的单位配置。
	 * @details A batch edit needs to start with existing unit configurations. The scan can leave their values unloaded when all the caller needs is paths, or include balance values for a roster comparison. / 批量编辑先要圈定现有单位。只需要路径时可以省去加载数值，做全军数值对照时同一次扫描还能带出数值。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use options.query to narrow asset paths. Set options.load_fields=true for a balance overview and pass a result path to unit_get for one unit's details. / 用 options.query 缩小对象路径范围。要快速看数值就开 options.load_fields，详细查看一个单位时把返回的路径交给 unit_get。
	 *
	 * @param[in] OptionsJson MCP options. Use query for a path fragment and load_fields to include balance fields. / MCP 的 options。query 按路径片段筛选，load_fields 决定是否读取数值字段。
	 * @return units, count, and total_scanned. / 返回单位列表 units、结果数 count 和扫描数 total_scanned。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitList(const FString& OptionsJson);

	/**
	 * @brief unit_get Reads a unit configuration or a Unit Source blueprint / 读取单位配置或单位源蓝图。
	 * @details A Source blueprint and its generated unit can diverge after a source edit. Read the source's export path and report when the question is which version the game can actually see. / 源蓝图改过以后，导出的单位可能还停在上一次制作结果。要查游戏读到哪一版，可以从源蓝图的导出去向和报告追到运行时配置。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass unit_path. Use options.detail to choose the amount of data or options.include_defaults to include fields with their default values. For a Source blueprint, inspect the export target and last export report. / 填写 unit_path。用 options.detail 选择读取深度，需查看默认值字段时开 options.include_defaults。源蓝图还可查看导出目标和最近的导出报告。
	 *
	 * @param[in] UnitPath MCP unit_path. Object or package path of a unit asset or Source blueprint. / MCP 的 unit_path，填写单位资产或源蓝图的对象路径或包路径。
	 * @param[in] OptionsJson MCP options. Set detail to choose the amount of data and include_defaults to include default-valued fields. / MCP 的 options。用 detail 选择详略，用 include_defaults 返回默认值字段。
	 * @return Asset identity, Data, and detail level. A Source read also gives export_path, exported_unit, and last_report. / 返回资产身份、Data 与详略级别。源蓝图另有 export_path、exported_unit 和 last_report。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitGet(const FString& UnitPath, const FString& OptionsJson);

	/**
	 * @brief unit_get_schema Reports the fields accepted by unit writes / 查询单位写入接受的字段。
	 * @details A caller cannot infer a reflected field name or nested type from the display label in the editor. The schema provides the contract needed to produce a patch that the unit writer can interpret. / 编辑器里的显示名推不出反射属性名和嵌套类型。构造写入补丁前，需要这份字段约定让单位写入器能识别它。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Set options.recursive=true to expand nested types and options.depth to bound the expansion. Use a returned field name when constructing unit_data for unit_write. / 设 options.recursive=true 展开嵌套类型，用 options.depth 控制展开层数。构造 unit_write 的 unit_data 时，使用返回的字段名。
	 *
	 * @param[in] OptionsJson MCP options. Set recursive to inspect nested fields. / MCP 的 options。用 recursive 展开子字段。
	 * @return The asset_class and fields array. / 返回 asset_class 和 fields 数组。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitGetSchema(const FString& OptionsJson);

	/**
	 * @brief unit_export Writes unit balance data to a JSON or CSV file / 将单位数值导出为 JSON 或 CSV。
	 * @details Changing several units for balance needs a baseline that survives the editor session. This form reuses the unit scan and produces a file that can be compared against a later run. / 多单位调参需要一份离开编辑器也能保留的基线。这个入口复用单位扫描，留下可与后续导出比对的文件。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use the same asset filters as unit_list. Set options.format=csv for a table or json for a structured snapshot. Give options.output_path when the comparison needs a particular file. / 沿用 unit_list 的资产筛选。options.format 设 csv 供表格使用，设 json 得到结构化快照。需要固定输出文件时指定 options.output_path。
	 *
	 * @param[in] OptionsJson MCP options. Supply scan filters, format as json or csv, and optionally output_path. / MCP 的 options，包含扫描条件、json 或 csv 格式，可指定 output_path。
	 * @return output_path, unit_count, format, and exported fields. / 返回 output_path、unit_count、format 和字段列表。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitExport(const FString& OptionsJson);

	/**
	 * @brief 无状态增量写入单位或 BP_Source 字段；目标为 BP_Source 时直接触发 1:1 导出。
	 * @details 仅修改 UnitDataJson 中显式提及的字段，不缓存摘要、不回滚、不做隐式后处理。
	 * @param UnitPath 目标单位资产或 AMassBattleUnitSource 蓝图对象路径。
	 * @param UnitDataJson 包含待写入字段与可选 options/model_path 的 JSON 对象字符串。
	 * @param bSaveAssets 为 true 时将变更资产落盘保存。
	 * @pre UnitPath 指向已存在的有效单位资产或 BP_Source；若涉及模型导入，全局 Style 配置 <ProjectDir>/Config/MassBattleUnitStyles/default.massbattle_unit_style.json 已由项目侧配置完整。
	 * @post 提及的字段原样写入目标对象；若目标为 BP_Source，则 ExportedUnit 与 BP_Source 内容完全 1:1 一致。
	 * @return 包含写入结果与变更 diff 的 JSON 字符串。
	**/
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitMergeUpdate(const FString& UnitPath, const FString& UnitDataJson, bool bSaveAssets);

	/**
	 * @brief unit_create Creates a unit asset or a Unit Source blueprint / 创建单位资产或单位源蓝图。
	 * @details A finished unit is what a level can reference. A Source blueprint is an input to future authoring. Both are created here, but their initial data and follow-up work differ. / 关卡要引用的是制成的单位，后续还要编辑和重复导出时则需要源蓝图。这个入口都能创建，二者需要的初始数据和后续步骤不同。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Give create_spec.unit_path, or asset_name and package_path. Use create_spec.template_unit to inherit a unit. Set asset_type=source_actor for a Source blueprint that will export a runtime unit later. / 指定 create_spec.unit_path，或同时给出 asset_name 和 package_path。template_unit 可继承已有单位。要制作日后可以导出的源蓝图时，选 asset_type=source_actor。
	 *
	 * @param[in] CreateSpecJson MCP create_spec. Choose asset_type=source_actor for a Source blueprint. Supply unit_path and use template_unit, unit_data, vat_data_asset and export_path where applicable. / MCP 的 create_spec。用 asset_type=source_actor 选择源蓝图，填写 unit_path，并按需指定 template_unit、unit_data、vat_data_asset 和 export_path。
	 * @param[in] bSaveAssets MCP save_assets. Saves the new assets when true. / MCP 的 save_assets，为 true 时保存新资产。
	 * @return The created asset path and persistence result. / 返回新资产的路径和保存结果。
	 *
	 * @par Create a playable unit configuration / 创建运行时单位配置
	 * Supply create_spec.unit_path or both create_spec.asset_name and create_spec.package_path. Use template_unit to inherit a comparable unit's defaults, or omit it to use the project's default unit template. unit_data provides the new unit's overrides. / 指定 create_spec.unit_path，或同时填写 create_spec.asset_name 和 create_spec.package_path。template_unit 可继承同类单位的默认配置，省略时使用项目的默认单位模板。unit_data 填写新单位要覆盖的属性。
	 *
	 * @par Create an authoring blueprint / 创建单位源蓝图
	 * Set create_spec.asset_type=source_actor and supply the destination as above. template_unit can seed its unit fields. vat_data_asset can supply the data used to set up the skeletal driver, and export_path tells the blueprint where to export its finished unit. / 设 create_spec.asset_type=source_actor，并用上述方式指定创建路径。template_unit 为源蓝图提供起始配置，vat_data_asset 可为骨骼驱动组件提供数据，export_path 指定它以后导出单位成品的位置。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitCreate(const FString& CreateSpecJson, bool bSaveAssets);
	/**
	 * @brief 将 BP_Source 蓝图所见即所得地 1:1 导出为运行时 Mass 单位资产。
	 * @details 全量复制 BP_Source 的几何、挂点与 UnitData 至 ExportPath 指定的 ExportedUnit，不做差量过滤，也不叠加任何隐式后处理。
	 * @param SourcePath AMassBattleUnitSource 蓝图资产路径。
	 * @param bSaveAssets 为 true 时保存导出的单位与关联烘焙资产。
	 * @pre SourcePath 指向有效的 BP_Source 蓝图，且其内部组件、UnitData 与 ExportPath 已由调用方装配完毕。
	 * @post ExportedUnit 的全部属性与 BP_Source 保持 1:1 一致。
	 * @return 包含导出目标路径与执行状态的 JSON 字符串。
	**/
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitUpdateSource(const FString& SourcePath, bool bSaveAssets);

	/** Move a unit asset into a dated trash folder after reporting referencers. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitDeleteSoft(const FString& UnitPath, const FString& OptionsJson);


	/**
	 * @brief unit_delete Previews or performs unit deletion / 预览或执行单位删除。
	 * @details Retiring a source can leave its generated unit and callers behind. The preview shows the referencers and whether the generated asset is included before choosing a move or permanent deletion. / 停用一个源蓝图时，它导出的单位和引用者可能仍在。先看预览是否包含成品及相关引用，再选回收还是永久删除。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass unit_path and leave options.dry_run=true to inspect referencers and the destination. Set dry_run=false and choose delete_mode=soft for recovery or hard for permanent removal. / 填写 unit_path，保留 options.dry_run=true 查看引用和去向。执行时设 dry_run=false，用 delete_mode=soft 移到回收目录，或用 hard 永久删除。
	 *
	 * @param[in] UnitPath MCP unit_path. Select the unit asset or Source blueprint. / MCP 的 unit_path，指向单位资产或源蓝图。
	 * @param[in] OptionsJson MCP options. dry_run defaults to true. Select delete_mode and set trash_root or delete_exported_unit as needed. / MCP 的 options。dry_run 默认 true。用 delete_mode 选择删除方式，按需指定 trash_root 或 delete_exported_unit。
	 * @return A preview with would_delete, referencers, and applicability, or the deletion result. / 返回含 would_delete、引用及适用性的预览，或实际删除结果。
	 *
	 * @par Check what would be removed / 预览删除影响
	 * Use options.dry_run=true, the default. The preview shows referencers, whether the request can proceed, and the trash path for a soft delete. On a source blueprint, options.delete_exported_unit includes its generated configuration. / options.dry_run 默认为 true。预览返回引用者、是否可执行，以及软删除的回收路径。目标是源蓝图时，用 options.delete_exported_unit 把导出的单位也纳入预览。
	 *
	 * @par Remove from the original path and keep a recoverable copy / 移入回收目录
	 * Set options.dry_run=false and options.delete_mode=soft. The asset moves to a dated folder below options.trash_root, so it can be recovered if it is still needed. / 设 options.dry_run=false 和 options.delete_mode=soft。资产移入 options.trash_root 下按日期划分的目录，之后发现仍需要时可以找回。
	 *
	 * @par Permanently remove the asset / 永久删除
	 * Set options.dry_run=false and options.delete_mode=hard. Deletion is blocked for referenced assets unless options.allow_referenced=true. Review the returned referencers before deciding whether to proceed. / 设 options.dry_run=false 和 options.delete_mode=hard。资产存在引用时，会阻止删除，除非显式设置 options.allow_referenced=true。先核对返回的引用者，再决定是否执行。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitDelete(const FString& UnitPath, const FString& OptionsJson);

	/**
	 * @brief unit_find_assets Finds assets used to author units / 查找单位制作需要的资产。
	 * @details Authoring can begin with a mesh or bake before a MassBattle unit exists. A search limited to unit configurations would miss those inputs, so this endpoint searches the asset types used as sources. / 开工时可能只有网格或已有烘焙，单位配置还没创建。按单位列表找不到这些输入，因此这个入口按制作所需的资产类检索。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Set query.query to a name or path fragment and query.limit to cap the matches. Take the resulting mesh, blueprint, VAT or effect paths into the authoring calls. / 在 query.query 填名称或路径片段，query.limit 控制结果数。将返回的网格、蓝图、VAT 或特效路径交给制作工具。
	 *
	 * @param[in] QueryJson MCP query. Use query for a path fragment and limit to cap the number of matches. / MCP 的 query 对象。query 匹配路径片段，limit 限制结果数。
	 * @return assets with object paths, classes and package folders, and count. / 返回 count 和 assets，其中每项包含对象路径、类型和包目录。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitFindAssets(const FString& QueryJson);

	/**
	 * @brief unit_get_api_status Lists operations available in the unit API / 列出当前编辑器的单位工具能力。
	 * @details The registered MCP schema describes the Python entry points. This call reports the native unit API behind the current editor bridge, including its version. The tool names themselves are also discoverable through tools/list. / MCP 的工具签名来自 Python。这个入口能额外确认当前编辑器桥接后面的原生单位 API 版本。工具名本身可由 tools/list 取得。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Call without arguments to check the native unit API version and tool categories reported by the connected editor. / 无需传参，用于查看当前编辑器报告的原生单位 API 版本和操作类别。
	 *
	 * @return api_name, module and categorized tools. / 返回 api_name、module 和带分类的 tools。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Unit")
	static FString MCP_UnitGetApiStatus();
	
};
