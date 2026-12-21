// Copyright (c) 2025-2026 Winyunq. All rights reserved.
/**
 * @file MassBattleEffectAssetMCPApi.h
 * @brief Manage Niagara, Cascade, material and Blueprint effect assets and renderer defaults.
 * @details 查询并识别 Niagara、Cascade、材质和蓝图等特效资产，读取类型化摘要或确定性文本，再执行复制、未保存副本回滚或显式删除。渲染器接口读写 MassBattle FX 渲染器类默认值，包括 Niagara 系统、Burst 数据通道、特效子类型和批量大小。
 * 调用者从查询和检查结果取得真实资产路径与配置，再选择对应的资产操作或渲染配置工具。参数、默认行为和 JSON 返回结果在各公开函数中说明。
 */
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleEffectAssetMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleEffectAssetMCPApi, Log, All);

/**
 * @brief Inspect, copy and organize effect assets and configure Batch FX renderers / 检查、复制和整理特效资产，并配置批量特效渲染器。
 * @details A visual effect can span a Niagara system, a material, and a renderer Blueprint. The effect asset tools choose an inspection view based on the actual asset class so a caller can compare a source asset and the intended output. / 一套视觉特效可能涉及 Niagara 系统、材质和渲染器蓝图。特效资产工具按实际资产类型选择检查内容，方便对照来源与输出。
 *
 * @ProductDocument
 * @par Batch FX / 批量特效
 * A Batch FX renderer processes effect requests through the associated Niagara setup. The Burst channel carries one-shot effect requests. Its class defaults select the system and channel, the subtype, batch size and reuse cooldown. Read defaults before changing the renderer Blueprint to see which assets are currently connected. / 批量特效渲染器通过关联的 Niagara 配置处理特效请求，Burst 通道承载一次性的请求。类默认值选择系统、通道、子类型、批大小和复用冷却。修改渲染器蓝图前，可以读默认值确认它当前连了哪些资产。
 * @par Editing a copy / 用副本做编辑
 * Use effect_duplicate_asset with save_assets=false when a conversion first needs verification. The editor keeps track of the temporary copy so effect_discard_unsaved_duplicate can discard it if the conversion fails. This cleanup applies to a copy created by the current session before saving. / 转换结果需要先验证时，用 effect_duplicate_asset 且 save_assets=false。编辑器会跟踪这个临时副本，失败时可用 effect_discard_unsaved_duplicate 清理。此操作用于本会话创建且尚未保存的副本。
 */
UCLASS()
class MASSBATTLEEDITORMCP_API UMassBattleEffectAssetMCPApi : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * @brief effect_asset_get_api_status Lists the visual effect asset tools / 列出特效资产工具。
	 * @details This is the editor-side capability report for asset and renderer commands. The published tool names are already in tools/list, and this call reports the native implementation behind the bridge. / 这个入口报告编辑器端支持的资产和渲染器命令。公开名称已经在 tools/list 里，独立调用读取的是桥接后的原生实现状态。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Call without arguments to see available asset inspection, cloning and renderer configuration operations. / 无需传参，用它查看当前编辑器提供的资产检查、复制和渲染器配置操作。
	 *
	 * @return The API's identity and supported tools. / 返回接口身份和可用工具列表。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetGetApiStatus();

	/**
	 * @brief effect_asset_query Finds supported effect assets in a content folder / 在内容目录中查找受支持的特效资产。
	 * @details Converting a source effect can require a system, materials and textures before any of them are loaded. Class filtering locates that mixed set in one asset lookup. / 开始转换时，需要一起找系统、材质或纹理，且尚未加载它们。按类筛选使同一次资产检索可以覆盖这组输入。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use query.root and query.query to narrow the search. Give class paths in query.classes when looking for a particular type, and set recursive_classes to include derived classes. / 用 query.root 和 query.query 缩小目录和名称范围。只找某类资产时填 query.classes，需包含派生类时开 recursive_classes。
	 *
	 * @param[in] QueryJson MCP query. Supply query, root or path, limit, and optional class paths in classes. recursive_classes includes subclasses. / MCP 的 query。可填 query、root 或 path、limit 及 classes 中的类路径。recursive_classes 控制是否匹配子类。
	 * @return Asset matches, count, and the effective query and root. / 返回匹配资产、条数及实际使用的查询与根目录。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetQuery(const FString& QueryJson);

	/**
	 * @brief effect_asset_read_summary Inspects a visual effect asset using its actual type / 按实际类型读取特效资产摘要。
	 * @details A dependency path alone cannot explain how a source effect uses an asset. A class-specific summary exposes the settings that matter for preserving its visual behavior. / 只有依赖路径看不出原特效怎么使用这个资产。按类读摘要能查到适配时要保留的显示设置。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass an asset_path from effect_asset_query. Read the class-specific sections to inspect the dependencies and effect settings of that asset. / 传入 effect_asset_query 找到的 asset_path。查看该资产类型对应的摘要，以了解实际依赖和特效配置。
	 *
	 * @param[in] AssetPath MCP asset_path. Unreal object path of the effect asset. / MCP 的 asset_path，填写特效资产的 Unreal 对象路径。
	 * @param[in] OptionsJson MCP options. Pass an empty object for the default summary. / MCP 的 options。空对象使用默认摘要。
	 * @return Asset identity and type-specific inspection fields. / 返回资产身份和与类型对应的检查字段。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetReadSummary(const FString& AssetPath, const FString& OptionsJson);

	/**
	 * @brief effect_asset_export_text Exports an effect asset summary as comparable text / 将特效资产摘要导出为可对比的文本。
	 * @details A review across editor sessions needs a stable artifact to compare. The text snapshot retains asset settings and dependencies without requiring both sessions to be open. / 审阅跨了多个编辑会话时，需要稳定的对照物。文本快照留下资产设置和依赖，两个会话不用同时打开。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass asset_path and use options.write_file to control whether to write the returned text to disk. Capture the same asset before and after a conversion for comparison. / 传入 asset_path，用 options.write_file 控制是否写文件。对同一资产在转换前后各导出一次，可以比对结果。
	 *
	 * @param[in] AssetPath MCP asset_path. Unreal object path of the effect asset. / MCP 的 asset_path，填写特效资产的 Unreal 对象路径。
	 * @param[in] OptionsJson MCP options. Set write_file to save the text as a file. / MCP 的 options。用 write_file 将文本保存成文件。
	 * @return The summary and text, plus text_path when a file is written. / 返回摘要和文本。写入文件时另给出 text_path。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetExportText(const FString& AssetPath, const FString& OptionsJson);

	/**
	 * @brief effect_asset_soft_delete Previews or moves an effect asset into trash / 预览或将特效资产移入回收目录。
	 * @details Effects can share a resource that an author assumes is obsolete. Listing referencers before moving it gives the author a chance to replace those references. / 多个特效可能共用一个看似已经不用的资源。回收前列出引用者，便于先把还在用的引用换掉。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass asset_path and use options.dry_run=true to view referencers and the trash destination. When ready to move, set dry_run=false with the applicable allow options. / 传入 asset_path，设 options.dry_run=true 查看引用者和回收位置。执行移动时设 dry_run=false，并填写适用的允许选项。
	 *
	 * @param[in] AssetPath MCP asset_path. Unreal object path of the effect asset. / MCP 的 asset_path，填写特效资产的 Unreal 对象路径。
	 * @param[in] OptionsJson MCP options. Use dry_run or preview_only for a preview and trash_root or trash_package_path for the destination. Referenced and unsafe moves require the corresponding overrides. / MCP 的 options。dry_run 或 preview_only 用于预览，trash_root 或 trash_package_path 选择目标。含引用或非安全移动需要对应的授权选项。
	 * @return applicable, blocked_reason, trash_path and moved. / 返回 applicable、blocked_reason、trash_path 和 moved。
	 *
	 * @par See whether the asset can be retired / 预览能否回收
	 * Leave options.dry_run=true. The response shows hard and soft referencers and the planned trash location. Use options.trash_root or options.trash_package_path when the asset should be moved to a particular recovery area. / options.dry_run 保持 true，查看硬引用、软引用和预计的回收位置。资产需要移到指定回收位置时，可用 options.trash_root 或 options.trash_package_path。
	 *
	 * @par Retire the asset while retaining it for recovery / 执行可恢复的回收
	 * Set options.dry_run=false to execute the move. The call requires options.allow_unsafe_asset_move to authorise the move in the active editor. If the asset has referencers, replace them first or explicitly set options.allow_referenced=true. / 设 options.dry_run=false 执行移动。当前编辑器里实际移动需要用 options.allow_unsafe_asset_move 授权。如有引用，先替换引用，或显式设 options.allow_referenced=true。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetSoftDelete(const FString& AssetPath, const FString& OptionsJson);

	/**
	 * @brief effect_duplicate_asset Copies an effect asset into a specified folder / 将特效资产复制到指定目录。
	 * @details The original is needed as a reference while editing a variant. Making an unsaved copy creates a working asset that can be compared and discarded in the same session. / 做变体时还要保留原件作比较基准。创建未保存副本可以在同一会话里编辑、比对，失败时丢弃。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Give source_asset_path, new_asset_name and package_path. Set save_assets=false to leave a disposable copy for editing and comparison. / 填写 source_asset_path、new_asset_name 和 package_path。设 save_assets=false，可以留下用于编辑和比对、失败时可以丢弃的副本。
	 *
	 * @param[in] SourceAssetPath MCP source_asset_path. Existing asset to copy. / MCP 的 source_asset_path，填写来源资产。
	 * @param[in] NewAssetName MCP new_asset_name. Name for the duplicate. / MCP 的 new_asset_name，填写副本名称。
	 * @param[in] PackagePath MCP package_path. Destination package folder such as /Game/Effects. / MCP 的 package_path，填写 /Game/Effects 这类目标包目录。
	 * @param[in] bSaveAssets MCP save_assets. Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
	 * @return The duplicate asset_path, package and saved status. / 返回副本的 asset_path、package 和 saved 状态。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectDuplicateAsset(const FString& SourceAssetPath, const FString& NewAssetName, const FString& PackagePath, bool bSaveAssets);

	/**
	 * @brief effect_discard_unsaved_duplicate Removes an unsaved effect copy created in this editor session / 清理本次编辑器会话创建的未保存特效副本。
	 * @details A conversion that fails should be able to abandon its unsaved candidate. The duplicate tracker identifies which working asset can be discarded safely. / 转换失败时需要丢掉这次的试验成品。复制记录用来确认哪份未保存资产属于这次工作。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass the asset_path returned by effect_duplicate_asset while it is still unsaved and tracked by this editor session. / 将 effect_duplicate_asset 返回的 asset_path 传进来，适用于本次编辑器会话仍在跟踪的未保存副本。
	 *
	 * @param[in] AssetPath MCP asset_path. Exact duplicate path returned by effect_duplicate_asset. / MCP 的 asset_path，填写 effect_duplicate_asset 返回的准确副本路径。
	 * @return Asset and package identity, discarded status and deleted_count. / 返回资产和包身份、discarded 状态及 deleted_count。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectDiscardUnsavedDuplicate(const FString& AssetPath);

	/**
	 * @brief batch_fx_read_renderer_defaults Reads inherited defaults for a Batch FX renderer / 读取批量特效渲染器的默认值。
	 * @details A Niagara system can be correct while a renderer class still points at the wrong template or channel. Read the class default object to check which connection a new actor would inherit. / Niagara 系统本身正确，渲染器类仍可能指向错误的模板或通道。读类默认对象才能确认新 Actor 会继承哪组连接。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass target_class_path and read the renderer's inherited Niagara template, channel and batch settings before updating them. / 填写 target_class_path，在更新前查看这一渲染器类的 Niagara 模板、数据通道和批处理默认值。
	 *
	 * @param[in] TargetClassPath MCP target_class_path. Blueprint or class path resolving to a MassBattle FX renderer. / MCP 的 target_class_path，填写 MassBattle 特效渲染器的蓝图或类路径。
	 * @return defaults containing the Niagara system, Burst channel, subtype, batch size and cooldown. / 返回 defaults，包含 Niagara 系统、Burst 通道、子类型、批大小和冷却时间。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_BatchFxReadRendererDefaults(const FString& TargetClassPath);

	/**
	 * @brief batch_fx_set_renderer_defaults Updates the defaults inherited from a Batch FX renderer class / 更新批量特效渲染器类的默认设置。
	 * @details Assigning a system on one actor would leave all newly created instances using the old defaults. This call changes the Batch FX renderer class defaults used by those future instances. / 只改一个 Actor 的模板，之后新建的实例仍会继承旧配置。这个入口写的是 Batch FX 渲染器类默认值，供之后创建的实例继承。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass target_class_path and the Niagara or channel paths and settings to update. For render_batch_size supply a positive value to change it. Negative subtype or pooling_cooldown values preserve those settings. / 填写 target_class_path，再给出需要更新的 Niagara、通道路径及设置。render_batch_size 用正值更新，subtype 和 pooling_cooldown 传负值沿用已存值。
	 *
	 * @param[in] TargetClassPath MCP target_class_path. Renderer Blueprint or class to edit. / MCP 的 target_class_path，填写要改的渲染器蓝图或类。
	 * @param[in] NiagaraSystemPath MCP niagara_system_path. Selects a Niagara system. An empty string preserves the current reference. / MCP 的 niagara_system_path。填写系统路径，空字符串沿用当前引用。
	 * @param[in] NdcBurstFxPath MCP ndc_burst_fx_path. Selects a Niagara Data Channel asset. An empty string preserves the current channel. / MCP 的 ndc_burst_fx_path。填写 Niagara 数据通道路径，空字符串沿用当前通道。
	 * @param[in] SubType MCP subtype. Use a negative value to retain the subtype index. / MCP 的 subtype，负值沿用当前子类型索引。
	 * @param[in] RenderBatchSize MCP render_batch_size. Positive batch size. Nonpositive values retain the setting. / MCP 的 render_batch_size，正值设置批大小，非正值沿用。
	 * @param[in] PoolingCooldown MCP pooling_cooldown. Cooldown in seconds. A negative value retains the setting. / MCP 的 pooling_cooldown，单位秒，负值沿用。
	 * @param[in] bSaveAssets MCP save_assets. Save modified assets when true. / MCP 的 save_assets，为 true 时保存修改后的资产。
	 * @return The effective renderer defaults and save result. / 返回实际生效的渲染器默认值和保存结果。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_BatchFxSetRendererDefaults(const FString& TargetClassPath, const FString& NiagaraSystemPath, const FString& NdcBurstFxPath, int32 SubType, int32 RenderBatchSize, float PoolingCooldown, bool bSaveAssets);
};
