// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleProjectileMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleProjectileMCPApi, Log, All);

/**
 * @brief Configure and validate projectiles used by MassBattle unit attacks / 配置和校验 MassBattle 单位攻击使用的投射物。
 * @details A projectile DataAsset describes movement, lifetime, triggers, damage and the effects attached to those stages. A unit's projectile entry refers to that asset. Keeping the settings together makes it possible to reuse and inspect the same projectile configuration. / 投射物 DataAsset 定义移动、寿命、触发、伤害和各阶段的特效。单位的投射物条目引用这个资产，因此同一份配置可以复用和单独检查。
 *
 * @ProductDocument
 * @par Configuration depends on the mode / 按模式配置
 * The movement and damage mode determine which fields take effect. Use projectile_get for the active fields and projectile_get_schema for enum values, edit conditions and array rules. Normal projectile damage is owned by the projectile configuration when the unit attack uses TimeOfHitAction=None. / 移动和伤害模式决定哪些字段生效。用 projectile_get 查看当前生效字段，用 projectile_get_schema 查询枚举、可编辑条件和数组写入规则。单位攻击使用 TimeOfHitAction=None 时，普通投射物伤害由投射物配置负责。
 * @par Validating behavior / 校验行为
 * Use projectile_validate after changing movement, arrival or damage. It can report lifecycle combinations such as a full explosion configured both on hit and on removal. Creation and write calls validate a temporary candidate before applying it to the asset. / 修改移动、到达或伤害后，用 projectile_validate 检查配置。它能报告命中和移除同时配置完整爆炸等生命周期组合。创建与写入会先校验临时候选，再应用到正式资产。
 */
UCLASS()
class MASSBATTLEEDITORMCP_API UMassBattleProjectileMCPApi : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * @brief projectile_get_api_status Shows the projectile tools supported by the editor / 查询编辑器支持的投射物工具。
	 * @details This reads the projectile interface version and configuration type from the editor. The same client-side names are already listed by MCP tool discovery. / 这个调用从编辑器读取原生投射物接口版本和配置类型。公开工具名称也可以从 MCP 工具发现中取得。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Call without arguments to check the native projectile API version and supported asset type before constructing requests. / 无需传参。构造请求前，用它查看原生投射物 API 版本和支持的资产类。
	 *
	 * @return API version, supported asset type, write contract and tools. / 返回 API 版本、资产类型、写入约定和工具列表。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileGetApiStatus();

	/**
	 * @brief projectile_list Lists projectile configuration assets / 列出投射物配置资产。
	 * @details A single projectile config may be shared by several units. Search existing paths before cloning or tuning a shared config. / 一份投射物配置可以被多队单位共用。复制或调参前先检索已有路径，可以找到真正被共用的配置。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use options.query to match path or name and options.limit to cap results. Set options.load_fields for a quick comparison across projectile assets. / 用 options.query 匹配名称或路径，options.limit 限制数量。打开 options.load_fields 可快速比较多份投射物的数值。
	 *
	 * @param[in] OptionsJson MCP options. Use query for path matching, limit for the result count, and load_fields for authored values. / MCP 的 options。query 匹配路径，limit 限制条数，load_fields 请求读取配置值。
	 * @return Asset summaries, searched roots, count, and total_scanned. / 返回资产摘要、搜索范围、count 和 total_scanned。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileList(const FString& OptionsJson);

	/**
	 * @brief projectile_query Searches projectile configurations by asset path or name / 按资产路径或名称搜索投射物配置。
	 * @details The full argument is forwarded to projectile_list, so this is a second public name for the same scan and result. / 整个请求会转交给 projectile_list。两者是同一项检索的两个公开名称。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass query.query, query.limit or the same scan options used by projectile_list. Its result uses the projectile_list response fields. / 用 query.query、query.limit 或 projectile_list 接受的其他扫描项。返回字段与 projectile_list 相同。
	 *
	 * @param[in] QueryJson MCP query. Use the projectile-list search text, roots, or result limit. / MCP 的 query，填写与列表操作相同的搜索文本、目录范围及数量限制。
	 * @return The matched asset summaries and scan counts. / 返回匹配资产摘要和扫描数量。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileQuery(const FString& QueryJson);

	/**
	 * @brief projectile_get Reads one projectile configuration / 读取单个投射物配置。
	 * @details When a movement mode changes, settings for the previous mode can still be stored. Active view explains current behavior and full view exposes data that a mode switch may reactivate. / 切换移动模式后，旧模式的参数可能仍保存在资产里。生效视图用于看当前行为，完整视图用于核对哪些值可能在切换模式后重新生效。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass projectile_path and set options.view=active for effective fields or full for all stored values. Request validation or referencers when diagnosing an existing asset. / 填写 projectile_path。options.view=active 看生效字段，full 查看全部已存数值。排查资产时还可请求校验或引用者。
	 *
	 * @param[in] ProjectilePath MCP projectile_path. Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
	 * @param[in] OptionsJson MCP options. Select view or detail. Use include_inactive, include_validation, or include_referencers for additional data. / MCP 的 options。使用 view 或 detail 选择视图，并按需打开 include_inactive、include_validation 和 include_referencers。
	 * @return Configuration in data, selected view, movement and damage modes, and requested reports. / 返回 data 配置、视图、移动和伤害模式及所请求的报告。
	 *
	 * @par Active and full views / 当前生效字段和完整字段
	 * Read the active view to work on the configured movement and damage mode. Request view=full and include_validation=true when auditing inherited settings or diagnosing why a projectile behaves differently after switching modes. / 日常调参先读 active 视图，查看当前移动和伤害模式在用的字段。检查继承配置或排查模式切换后的差异时，使用 view=full 和 include_validation=true。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileGet(const FString& ProjectilePath, const FString& OptionsJson);

	/**
	 * @brief projectile_get_schema Describes projectile fields and patch rules / 查询投射物字段及补丁规则。
	 * @details A property can be meaningful only in certain movement or damage modes. The schema exposes those branches and array merge rules before a patch is constructed. / 某项属性可能只在特定移动或伤害模式下有用。写补丁前需要知道这些分支，以及列表更新会合并、追加还是替换。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use options.depth to choose how far to expand reflected fields. Check the modes and array rules before building a projectile_write patch. / 用 options.depth 控制嵌套字段展开深度。构造 projectile_write 的补丁前，先核对模式和数组规则。
	 *
	 * @param[in] OptionsJson MCP options. Set depth to choose how far nested fields are expanded. / MCP 的 options。用 depth 控制嵌套字段的展开深度。
	 * @return Field definitions, mode conditions, and guidance on damage ownership and lifecycle triggers. / 返回字段定义、模式条件，以及伤害归属和生命周期触发约定。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileGetSchema(const FString& OptionsJson);

	/**
	 * @brief projectile_create Creates and validates a projectile configuration asset / 创建并校验投射物配置资产。
	 * @details A new configured projectile has to satisfy compatible movement, damage and trigger choices before units reference it. The tool builds a candidate from class defaults or a template and validates it before creating the asset. / 新投射物要先让移动、伤害和触发相互匹配，再交给单位引用。创建时先用默认或模板构造候选，校验后才生成资产。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Give create_spec.asset_name and package_path. Supply template_path if copying an existing config and check the returned validation before using the new asset. / 填写 create_spec.asset_name 和 package_path。要继承已有配置时加 template_path，使用新资产前看返回的校验结果。
	 *
	 * @param[in] CreateSpecJson MCP create_spec. Supply asset_name and an Unreal package_path such as /Game/Projectiles. Optionally provide template_path and initial data. / MCP 的 create_spec。指定 asset_name 及 /Game/Projectiles 这类 package_path，可按需提供 template_path 和初始数据。
	 * @param[in] bSaveAssets MCP save_assets. Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
	 * @return The asset and template paths, applied fields, resulting data and saved status. An occupied destination returns an error. / 返回资产和模板路径、已应用字段、结果配置及 saved。目标已有资产时返回错误。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileCreate(const FString& CreateSpecJson, bool bSaveAssets = true);

	/**
	 * @brief projectile_write Applies a partial update to a projectile asset / 局部更新投射物资产。
	 * @details Units already reference the target asset, so a bad partial edit would affect all of them. The patch is applied to a temporary copy and checked before updating the shared config. / 单位已经引用目标资产，局部改坏会影响所有引用者。因此先把补丁写入临时副本，通过检查后再写正式配置。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass projectile_path and the changed fields in patch. List entries merge by index by default. Use patch.options.append_arrays or array_mode=replace for intentional length or layout changes. / 填写 projectile_path，patch 指定要改的字段。列表默认按下标合并。确实要增加条目或重做整组时，使用 patch.options.append_arrays 或 array_mode=replace。
	 *
	 * @param[in] ProjectilePath MCP projectile_path. Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
	 * @param[in] PatchJson MCP patch. Supply a nonempty object using Unreal property names. / MCP 的 patch，使用 Unreal 属性名填写非空对象。
	 * @param[in] bSaveAssets MCP save_assets. Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
	 * @return Changed field paths, resulting data, validation and saved status. / 返回变更字段路径、结果配置、校验报告和 saved 状态。
	 *
	 * @par Update particular entries / 按下标改现有条目
	 * Use the array property under patch and provide the entries to merge by index. Omitted fields on an existing entry retain their values. This is the default for tuning an existing trigger or effect. / 在 patch 里填写列表属性，按下标合并对应条目。已有条目中没填的字段沿用原值。这是调一条现有触发器或特效时的默认方式。
	 *
	 * @par Extend a trigger or effect list / 增加触发或特效条目
	 * Set patch.options.append_arrays=true when the patch needs to add entries beyond the current end. Existing indices still merge; appended entries must start at the next index. / 补丁需要在列表末尾增加条目时，设 patch.options.append_arrays=true。原有下标仍按合并规则更新，新条目从列表末尾的下一个下标开始。
	 *
	 * @par Replace a whole list / 替换整组配置
	 * Set patch.options.array_mode=replace and supply the full list that should remain. Provide an empty list when the desired result is to remove every entry. / 设 patch.options.array_mode=replace，并提供替换后应保留的完整列表。确实要清空全部条目时，可以传空列表。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileWrite(const FString& ProjectilePath, const FString& PatchJson, bool bSaveAssets = true);

	/**
	 * @brief projectile_validate Checks whether a configured projectile is consistent / 校验投射物的配置是否一致。
	 * @details Write and create already preflight their candidates. This check is for a configuration that already exists, including one changed by other editor paths. / 写入和创建已经校验各自的候选。这个独立入口负责检查已经存在的配置，包括从编辑器其他入口改过的资产。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass projectile_path and inspect the configuration findings. Set options.include_referencers to see which callers might be affected by a fix. / 传入 projectile_path，查看配置校验发现。用 options.include_referencers 列出可能受修复影响的引用者。
	 *
	 * @param[in] ProjectilePath MCP projectile_path. Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
	 * @param[in] OptionsJson MCP options. Set include_referencers to list referencing assets. / MCP 的 options。用 include_referencers 获取引用此配置的资产。
	 * @return The validation report and optional referencers. / 返回 validation 和按需提供的引用资产。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileValidate(const FString& ProjectilePath, const FString& OptionsJson);

	/**
	 * @brief projectile_delete Previews or executes projectile removal / 预览或执行投射物资产移除。
	 * @details Removing a shared projectile path can strand all referencing units. Preview tells the caller which references need replacement and whether the selected removal is viable. / 移除一个共用投射物路径可能影响多份单位配置。预览用于找出要换掉的引用，并查看所选移除方式能否执行。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass projectile_path with options.dry_run=true to see referencers and the destination. Choose soft or hard in options.mode and set the required allow fields for the actual operation. / 填写 projectile_path，留 options.dry_run=true，先查引用者和去向。实际执行时用 options.mode 选 soft 或 hard，按该方式填写相应的允许字段。
	 *
	 * @param[in] ProjectilePath MCP projectile_path. Unreal object path of the projectile configuration asset. / MCP 的 projectile_path，填写投射物配置资产的 Unreal 对象路径。
	 * @param[in] OptionsJson MCP options. dry_run defaults to true. mode selects the removal mode, and trash_root selects the trash folder. Override referenced, unsafe, or hard operations only with the corresponding explicit allow option. / MCP 的 options。dry_run 默认 true。mode 选择移除方式，trash_root 选择回收目录。含引用、非安全移动和硬删除各自需要显式的允许选项。
	 * @return Referencers, applicability and blocking reason. Execution reports the trash path or deleted count. / 返回引用、可执行性及阻挡原因。执行结果给出回收路径或实际删除数量。
	 *
	 * @par Check references and destination / 预览引用和去向
	 * Leave options.dry_run=true to inspect the referencers and whether the selected mode can proceed. In soft mode the report gives the destination below options.trash_root. / options.dry_run 保持 true，查看引用者和所选方式是否可执行。软删除预览还给出 options.trash_root 下的回收去向。
	 *
	 * @par Move into trash / 移入回收目录
	 * Set options.mode=soft and options.dry_run=false. Moving a loaded asset requires options.allow_unsafe_asset_move=true. The reference check also requires options.allow_referenced=true if there are referencers. / 设 options.mode=soft 和 options.dry_run=false。实际移动已加载的资产需要 options.allow_unsafe_asset_move=true。存在引用时还需 options.allow_referenced=true。
	 *
	 * @par Permanently delete / 永久删除
	 * Set options.mode=hard, options.dry_run=false and options.allow_hard_delete=true to request permanent removal. Referencers require replacement or an explicit options.allow_referenced override. / 设 options.mode=hard、options.dry_run=false 和 options.allow_hard_delete=true，要求永久删除。存在引用时需要先替换引用，或显式允许 options.allow_referenced。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|Projectile")
	static FString MCP_ProjectileDelete(const FString& ProjectilePath, const FString& OptionsJson);
};
