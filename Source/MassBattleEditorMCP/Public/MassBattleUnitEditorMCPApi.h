// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleEditorVatSource.h"
#include "MassBattleUnitEditorMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleUnitEditorMCPApi, Log, All);

class UMassBattleATTDataAsset;

/**
 * @brief Build VAT units from skeletal meshes or Actors, then organize the generated assets / 把骨骼网格体或 Actor 制作为 VAT 单位，并整理生成资产。
 * @details MassBattleEditor provides Blueprint-callable asset conversion tools. This MCP API combines them into editor operations that can be previewed, validated and applied. / 原 MassBattleEditor 模块提供可从蓝图调用的编辑工具，将外购资产转换为适配 MassBattle 的数据。本 API 把这些工具组合成可预览、校验和执行的 MCP 操作。
 *
 * @ProductDocument
 * @par Skeletal meshes / 骨骼网格体
 * A Skeletal Mesh associates mesh vertices with a skeleton through skin weights. When a bone moves, its influenced vertices deform with it. This supports animation blending, modular characters and attachments on bones. Each actively animated skeletal component needs pose updates and skinning work, which accumulates when many similar units are visible. / 骨骼网格体用蒙皮权重把顶点关联到骨骼。骨骼运动时，受它影响的顶点跟着变形。这样可以做动画混合、模块化角色和骨骼挂件。每个独立播放动画的骨骼组件都要更新姿势并蒙皮，大量单位同时可见时，这些开销会累积。
 * @par Vertex animation textures / VAT 动画纹理
 * VAT samples selected animations in the editor and stores the samples in textures. MassBattle's bone mode stores bone transforms, and vertex mode stores vertex motion. A material decodes the selected frame on a static mesh, so matching units can share baked data and mesh rendering resources. Baking trades texture storage for lower per-instance animation work and playback uses the available baked clips. / VAT 在编辑器里对选定动画采样，把结果存到纹理。MassBattle 的骨骼模式保存骨骼变换，顶点模式保存顶点运动。材质在静态网格上读取并解码指定帧，同类单位可以共用烘焙数据和网格渲染资源。它用纹理存储换取更少的实例动画计算，播放内容由已烘焙的动作决定。
 * @par From source to unit / 从来源到单位
 * Choose a Skeletal Mesh or inspect an Actor Blueprint. The Actor path assembles the participating body meshes and attachments into a skeletal mesh. VAT creation builds static LODs, bakes the animation textures and sets their lookup UVs and material parameters. It writes the resulting renderer and action slots to the unit configuration. Use the plan and validation tools to check input assets and destination paths before the apply call. / 可以直接选择骨骼网格体，也可以先检查 Actor 蓝图。Actor 路径先把参与制作的身体网格和挂件装配为骨骼网格体。制作阶段生成静态 LOD，烘焙动画纹理，配置查找 UV 和材质参数，再把渲染器与动作槽写入单位配置。执行前可用计划和校验工具检查来源资产与输出路径。
 */
UCLASS()
class MASSBATTLEEDITORMCP_API UMassBattleUnitEditorMCPApi : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Bake through AnimToTexture and refresh the baked static mesh's UV channel data. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|VAT")
	static bool BakeVatTextures(UMassBattleATTDataAsset* DataAsset, float SampleRate);

	/** Resolve source-based defaults without generating assets; explicit non-empty values win. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|VAT Source")
	static bool ResolveVatSourceDefaults(
		const FMassBattleMCPVatSource& Source,
		const FString& SearchPath, const FString& PackagePath, const FString& UnitName,
		USkeletalMesh*& OutPreviewSkeletalMesh,
		FString& OutSearchPath, FString& OutPackagePath, FString& OutUnitName,
		FString& OutErrorMessage);

	/** Prepare a mesh or assemble an Actor through the existing MCP assembly workflow. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|VAT Source")
	static bool PrepareVatSourceMesh(
		const FMassBattleMCPVatSource& Source,
		UPARAM(ref) FString& SearchPath,
		UPARAM(ref) FString& PackagePath,
		UPARAM(ref) FString& UnitName,
		USkeletalMesh*& OutSkeletalMesh,
		bool& bOutUsedActor,
		FString& OutSearchPath,
		FString& OutErrorMessage);

	/**
	 * @brief editor_list_profiles Lists installed style profiles and authoring recipes / 列出已安装的风格与制作配方。
	 * @details Most units share import conventions. Listing installed profile IDs lets an editor select an existing convention before supplying per-unit overrides. / 同批单位往往共享制作约定。先取得已安装的预设 ID，就能选定一套规则，只提交这个单位特有的覆盖值。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Call with empty options to get available authoring recipes and style profile identifiers. Pass one identifier to editor_get_profile to inspect its defaults. / 直接调用可列出制作配方和风格预设 ID。将一个 ID 交给 editor_get_profile，查看实际默认值。
	 *
	 * @param[in] OptionsJson MCP options. An empty object lists the available profiles. / MCP 的 options。空对象列出可用配置。
	 * @return Style and recipe profiles with their IDs. / 返回风格配置、制作配方及其 ID。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorListProfiles(const FString& OptionsJson);

	/**
	 * @brief editor_get_profile Reads one style profile or recipe / 读取一项风格配置或配方。
	 * @details A profile ID alone does not show which settings an omitted field will inherit. The full profile is needed when reviewing a build that relies on those defaults. / 预设 ID 看不出省略某字段会采用什么值。审阅依赖默认值的制作计划时，需要读出这份预设的实际内容。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Set profile_type to style or recipe. Pass the profile_id from editor_list_profiles and review its defaults before using the profile in an edit. / profile_type 选 style 或 recipe，profile_id 取自 editor_list_profiles。用返回结果核对编辑操作将采纳的默认值。
	 *
	 * @param[in] ProfileType MCP profile_type. Use style or recipe. / MCP 的 profile_type，取 style 或 recipe。
	 * @param[in] ProfileId MCP profile_id. Identifier from editor_list_profiles. / MCP 的 profile_id，来自 editor_list_profiles。
	 * @return Profile contents and source file. Invalid or missing profiles return an error. / 返回配置内容和来源文件。配置无效或缺失时返回错误。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorGetProfile(const FString& ProfileType, const FString& ProfileId);

	/** Plan a staged unit authoring workflow across prepare, animation update, VAT create/refresh, and organization steps. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanUnitAuthoringWorkflow(const FString& SpecJson);

	/** Apply a reviewed unit authoring workflow. SpecJson defaults to dry_run=true. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyUnitAuthoringWorkflow(const FString& SpecJson, bool bSaveAssets);

	/** Plan discovery, official-style naming, and optional source-folder organization for a purchased skeletal asset pack. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanPreparePurchasedAsset(const FString& SpecJson);

	/** Apply a reviewed purchased-asset preparation plan. SpecJson defaults to dry_run=true. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyPreparePurchasedAsset(const FString& SpecJson, bool bSaveAssets);

	/** Discover compatible animation sequences across explicit and style-configured search roots. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorDiscoverCompatibleAnimations(const FString& SkeletalMeshPath, const FString& OptionsJson);

	/** Plan adding or replacing a unit animation set using MassBattleEditor asset-discovery/conversion functions. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanAddAnimationsToUnit(const FString& UnitPath, const FString& SpecJson);

	/** Validate whether an animation-set edit can produce an applicable unit merge plan. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorValidateAddAnimationsToUnit(const FString& UnitPath, const FString& SpecJson);

	/** Convenience wrapper: plan animation-set edit and apply it when applicable. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyAddAnimationsToUnit(const FString& UnitPath, const FString& SpecJson, bool bSaveAssets);

	/**
	 * @brief editor_plan_create_vat_unit Previews the assets and paths needed to build a VAT unit / 预览制作 VAT 单位所需资产及输出路径。
	 * @details One bake writes a mesh, textures and playback configuration. Resolve the chosen inputs and paths up front so the caller can see when an omitted option points the outputs somewhere unexpected. / 一次烘焙会生成网格、纹理和播放配置。先算清实际输入和输出路径，才能发现某个省略项是否把成品导向了意料之外的位置。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Give spec.skeletal_mesh, unit_name and target_package_path with the intended settings. Inspect the resolved input and destination assets before validating or building. / 用 spec.skeletal_mesh、unit_name 和 target_package_path 指定网格和目标，连同预期配置一起提交。执行或校验前先看解析出的输入、产物和路径。
	 *
	 * @param[in] SpecJson MCP spec. Supply skeletal_mesh, unit_name and target_package_path. Use target_unit for an existing unit or template_unit and target_unit_package_path for a new one. / MCP 的 spec。填写 skeletal_mesh、unit_name 和 target_package_path。已有单位用 target_unit，新单位用 template_unit 和 target_unit_package_path。
	 * @return Resolved input and output paths, execution steps, and applicable or unresolved findings. / 返回解析后的输入输出路径、步骤以及适用性和待解决问题。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanCreateVatUnit(const FString& SpecJson);

	/**
	 * @brief editor_validate_create_vat_unit Checks whether a VAT specification is ready to build / 检查 VAT 制作规格是否可执行。
	 * @details A resolved path can still refer to a missing or incompatible asset. The build runs preflight automatically, and this separate call lets the caller check the same prerequisites without starting the bake. / 路径算出来了，仍可能指向缺失或不匹配的资产。制作流程会自动预检，单独的校验入口适用于还不准备开始烘焙的时候。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Send the same spec you intend to build. Use the findings to correct the mesh, animations, material and output paths before calling editor_apply_create_vat_unit. / 传入准备实际制作的 spec。根据校验报告补齐网格、动画、材质和输出路径，再调用 editor_apply_create_vat_unit。
	 *
	 * @param[in] SpecJson MCP spec. Use the VAT creation fields accepted by editor_apply_create_vat_unit. / MCP 的 spec，使用 editor_apply_create_vat_unit 接受的制作字段。
	 * @return valid, issues and execution_preview. / 返回 valid、issues 和 execution_preview。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorValidateCreateVatUnit(const FString& SpecJson);

	/**
	 * @brief editor_apply_create_vat_unit Builds a MassBattle unit that plays VAT animation on a static mesh / 制作通过静态网格播放 VAT 动画的 MassBattle 单位。
	 * @details Playback fails when the generated mesh, texture sampling and unit animation slots disagree. The build produces those dependent outputs together from the resolved VAT specification. / 网格、纹理采样和单位动画槽互相对不上，成品就播不了。这个入口用同一份规格生成这些相互依赖的产物。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass the skeletal mesh, destination, playback material and nonempty spec.animations, plus the renderer and bake settings described on the tool page. Choose dry_run for a preview and save_assets for disk output. / 给出骨骼网格、生成位置、播放材质、至少一项 spec.animations，以及详情中的渲染器和烘焙设置。用 dry_run 预览，用 save_assets 控制保存。
	 *
	 * @param[in] SpecJson MCP spec. Set skeletal_mesh, unit_name, target_package_path, parent_material, source_renderer_class, niagara_system, vat_sample_rate and animations. Use dry_run for a preview or overwrite_existing to allow output replacement. / MCP 的 spec。设置 skeletal_mesh、unit_name、target_package_path、parent_material、source_renderer_class、niagara_system、vat_sample_rate 和 animations。dry_run 预览，overwrite_existing 允许替换输出。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return Plan and validation in preview mode. Execution returns the output summary and recorded steps. The MCP compact_response argument controls the response size. / 预览返回计划和校验。执行返回生成摘要和步骤，MCP 的 compact_response 控制结果详略。
	 *
	 * @par Choosing the input / 如何选择来源
	 * Use this tool for a prepared Skeletal Mesh with the animation sequences you want to bake. If the final appearance is assembled from components or includes a socket-mounted weapon, plan and apply the Actor workflow so it assembles the source mesh first. Use an animation-only audit to inspect a previous bake without creating another unit. / 来源已经是一份骨骼网格且动作已选好时，用本工具。如果最终外观由多个组件组成，或武器通过挂点装配，走 Actor 制作流程，让它先合成来源网格。检查现有烘焙时可用动画审计接口。
	 *
	 * @par Check the actual build specification / 预演制作
	 * Set spec.dry_run=true and provide the inputs for the intended build. The response resolves the specification and reports validation and planned output paths. This lets the caller correct an asset selection before starting the bake. / 给出实际准备使用的输入，并设 spec.dry_run=true。结果会解析规格、返回校验结果和预计输出路径，方便在开始烘焙前纠正选错的资产。
	 *
	 * @par Build the mesh, textures and runtime unit / 烘焙并生成单位
	 * Set spec.dry_run=false to generate the assets after preflight. Use spec.target_unit to update an existing unit's VAT setup. For a new unit, use spec.template_unit, spec.target_unit_package_path and spec.subtype to specify its starting settings and destination. spec.overwrite_existing=true allows replacing generated assets at an existing path. save_assets controls whether the result is written to disk. / 设 spec.dry_run=false，通过预检后生成资产。用 spec.target_unit 更新已有单位的 VAT 设置。创建新单位时，用 spec.template_unit、spec.target_unit_package_path 和 spec.subtype 指定起始设置与成品位置。spec.overwrite_existing=true 允许替换已有路径上的生成资产。save_assets 决定是否将结果写入磁盘。
	 *
	 * @par MCP input compact_response
	 * Defaults to true for a shorter result in MCP. Use false to see the full execution report when investigating a build. An explicit compact_response in spec takes precedence. / MCP 默认为 true，返回精简结果。排查制作步骤时传 false 可看完整执行报告。若 spec 中已显式设置 compact_response，以其中的值为准。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyCreateVatUnit(const FString& SpecJson, bool bSaveAssets);

	/**
	 * @brief editor_plan_create_vat_unit_from_selection Previews a VAT build from selected editor assets / 预览从编辑器选区制作 VAT。
	 * @details The selected assets can include several meshes or animations, and the inferred spec may map them differently from what the caller expects. This entry exposes the resolved selection before passing it to the standard planner. / 选区里可能有多个网格和动画，自动匹配的结果未必符合预期。这个入口先展示解析结果，再用同一套 VAT 规划器计算产物。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Use the current Content Browser selection or give asset paths in options.selected_assets. Check the mesh, animation assignments and predicted output paths. / 用内容浏览器当前选区，或给 options.selected_assets 填对象路径。查看工具选出的网格、分配的动画和预计生成位置。
	 *
	 * @param[in] OptionsJson MCP options. Set selected_assets to supply an explicit list in place of the editor selection. Additional options complete the VAT specification. / MCP 的 options。用 selected_assets 给出明确选区，其他字段补全 VAT 规格。
	 * @return The selection, resolved_spec, plan and ready_to_apply flag. / 返回选区、resolved_spec、计划和 ready_to_apply。
	 *
	 * @par Use the editor's current selection / 使用编辑器当前选区
	 * Select a skeletal mesh and its animation assets in the Content Browser, then omit options.selected_assets. The plan reports the resolved sources and output paths. / 在内容浏览器里选中骨骼网格和对应动画，调用时省略 options.selected_assets。计划会列出实际解析出的来源和输出路径。
	 *
	 * @par Supply a selection by path / 使用调用方给出的资产选区
	 * Set options.selected_assets to the object paths of the chosen assets. In an automated batch this keeps the plan independent of whichever assets happen to be selected in the editor. / 在 options.selected_assets 填入选中资产的对象路径。自动批处理可以用确定的资产准备计划，避免受编辑器当时选中了什么影响。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanCreateVatUnitFromSelection(const FString& OptionsJson);

	/**
	 * @brief editor_apply_create_vat_unit_from_selection Builds a VAT unit using the resolved editor selection / 用解析后的编辑器选区制作 VAT 单位。
	 * @details This takes the editor or explicit selection as input, resolves a spec and calls the standard build. Its separate value is the selection adapter. / 这是标准制作用于处理选区的入口。额外承担的是把编辑器或显式选区转换成制作规格。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Keep the reviewed editor selection or pass options.selected_assets explicitly. Supply the remaining build options and call with save_assets for the output. / 保留已审阅的选区，或显式填写 options.selected_assets。补齐制作选项，再用 save_assets 控制保存。
	 *
	 * @param[in] OptionsJson MCP options. selected_assets supplies an explicit asset list. Other options control VAT creation. / MCP 的 options。selected_assets 可提供明确的资产清单，其他字段用于控制 VAT 制作。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return The resolved selection and spec, with apply_result or apply_summary. MCP compact_response controls the level of detail. / 返回解析出的选区和规格，以及 apply_result 或 apply_summary。MCP 的 compact_response 控制详略。
	 *
	 * @par Build from the editor's current selection / 制作当前选区里的单位
	 * Omit options.selected_assets to use assets currently selected in the Content Browser. Use this after reviewing the selection plan in the same editor state. / 省略 options.selected_assets，使用内容浏览器当前选中的资产。保持选区不变并审阅通过后，可以直接制作。
	 *
	 * @par Build from an explicit selection / 制作指定的一组资产
	 * Supply options.selected_assets with asset paths when the selection comes from another tool or a batch. Use options.dry_run to review the resolved plan and the chosen output before baking. / 选区来自另一个工具或一批待制作资产时，把对象路径填入 options.selected_assets。可以用 options.dry_run 在烘焙前核对解析结果和成品路径。
	 *
	 * @par MCP input compact_response
	 * Defaults to true for a shorter result in MCP. Use false to see the full execution report when investigating a build. An explicit compact_response in options takes precedence. / MCP 默认为 true，返回精简结果。排查制作步骤时传 false 可看完整执行报告。若 options 中已显式设置 compact_response，以其中的值为准。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyCreateVatUnitFromSelection(const FString& OptionsJson, bool bSaveAssets);

	/**
	 * @brief editor_inspect_actor_assembly Inspects how an Actor can be assembled for VAT / 检查 Actor 能否装配为 VAT 来源。
	 * @details The visible Actor can be assembled from separate body, equipment and material overrides. Reading the resolved assembly reveals which pieces and bind bones the bake would actually use. / Actor 的外观可能是身体、武器和覆盖材质拼出来的。先读实际装配结果，能查到烘焙会选哪些部件、绑定哪些骨骼。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass actor_path. Use options.component_overrides when selecting components or supplying overrides. Check the resolved materials, weapon binding and bounds before baking. / 填写 actor_path。要选择组件或覆写其配置时用 options.component_overrides。烘焙前核对实际材质、武器挂点和范围。
	 *
	 * @param[in] ActorPath MCP actor_path. Actor Blueprint or class object path. / MCP 的 actor_path，填写 Actor 蓝图或类路径。
	 * @param[in] OptionsJson MCP options. Use component_overrides to select included components or their authoring overrides. / MCP 的 options。用 component_overrides 选择参与装配的组件或覆盖设置。
	 * @return Component and binding reports, bounds, issues and can_assemble. / 返回组件和绑定报告、包围盒、问题及 can_assemble。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorInspectActorAssembly(const FString& ActorPath, const FString& OptionsJson);

	/**
	 * @brief editor_inspect_vat_animation Audits an existing VAT bake against its mesh and animations / 检查已有 VAT 烘焙与网格及动画的对应关系。
	 * @details A static-looking baked unit can come from missing frame motion, bad skin weights or a playback sampling mismatch. Measuring those separately narrows the diagnosis. / 烘焙资产齐全仍可能不动，原因可能是帧数据没变化、权重有问题，或播放采样错位。把这些项各自测出，便于定位哪一段不一致。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass spec.vat_data_asset and, when comparing against a particular mesh, supply skeletal_mesh or static_mesh. Inspect the motion, weights and playback lookup report. / 用 spec.vat_data_asset 指定烘焙数据。要与某个网格核对时，再填 skeletal_mesh 或 static_mesh。查看动作变化、权重和播放采样结果。
	 *
	 * @param[in] SpecJson MCP spec. Supply vat_data_asset or anim_to_texture_data_asset. Optional skeletal_mesh, static_mesh and ground_tolerance_uu (Unreal units) narrow the audit. / MCP 的 spec。填写 vat_data_asset 或 anim_to_texture_data_asset，可用 skeletal_mesh、static_mesh 及以 Unreal 单位表示的 ground_tolerance_uu 指定检查范围。
	 * @return Evidence for UVs, weights, animation motion and materials, plus detected issues. / 返回 UV、权重、动画运动和材质的检查结果及问题。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorInspectVatAnimation(const FString& SpecJson);

	/**
	 * @brief editor_plan_create_vat_unit_from_actor Previews VAT creation from an Actor Blueprint / 预览从 Actor 蓝图制作 VAT 单位。
	 * @details Actor baking has an extra assembly output before normal VAT outputs. Previewing both stages shows which body and weapon lead to which intermediate mesh and final unit. / Actor 烘焙比普通网格多一步装配。预览把身体和武器、中间网格、最终单位的路径连起来，便于核对选择。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Set spec.actor_class, output name and destination, with component_overrides for the intended assembly. Check the selected pieces and downstream bake layout before building. / 在 spec 中指定 actor_class、名称和目标位置，需要指定装配方式时再给 component_overrides。开始制作前核对装了哪些部件、烘焙会生成到哪里。
	 *
	 * @param[in] SpecJson MCP spec. Set actor_class, output folder/name, and optional component_overrides and VAT settings. / MCP 的 spec。设置 actor_class 和输出目录或名称，按需填写 component_overrides 及 VAT 配置。
	 * @return The proposed assembled mesh, resolved_vat_spec, applicability and issues. / 返回计划装配网格、resolved_vat_spec、适用性和问题。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanCreateVatUnitFromActor(const FString& SpecJson);

	/**
	 * @brief editor_apply_create_vat_unit_from_actor Assembles an Actor and builds its VAT unit / 装配 Actor 并制作对应的 VAT 单位。
	 * @details A VAT bake consumes one skeletal mesh. The Actor input can contain several components, so this form first assembles the mesh and then hands it to the standard VAT build. / VAT 烘焙读的是一份骨骼网格。Actor 可能包含多个部件，因此这个入口先组装网格，再交给标准烘焙。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Set spec.actor_class and the VAT settings. Use dry_run to review the assembly, or execute to create the intermediate skeletal mesh and bake its VAT unit. / 填写 spec.actor_class 和 VAT 设置。用 dry_run 预演装配，确认后执行，生成中间骨骼网格并烘焙成 VAT 单位。
	 *
	 * @param[in] SpecJson MCP spec. Supply actor_class and VAT settings. Use assembled_skeletal_mesh_path to set the assembly destination, overwrite_existing to allow replacement, or dry_run for a preview. / MCP 的 spec。填写 actor_class 和 VAT 设置。assembled_skeletal_mesh_path 指定装配输出，overwrite_existing 允许替换，dry_run 用于预览。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return The plan or the assembled mesh, resolved VAT specification and vat_result. / 返回计划，或装配网格、解析后的 VAT 规格和 vat_result。
	 *
	 * @par Preview the assembly and planned bake / 预演 Actor 装配和烘焙
	 * Supply spec.actor_class and set spec.dry_run=true. Use the resolved assembly and bake plan to check the body, weapon and destination before generating assets. / 填写 spec.actor_class 并设 spec.dry_run=true。先用返回的装配信息和烘焙计划核对身体、武器和成品路径，再决定是否生成资产。
	 *
	 * @par Generate VAT from the assembled Actor / 从装配后的 Actor 生成 VAT
	 * Set spec.dry_run=false to assemble and bake from the selected components. Set spec.assembled_skeletal_mesh_path when the intermediate mesh needs a particular destination. Use save_assets to retain the generated assets. / 设 spec.dry_run=false，把选定组件装配成骨骼网格并开始烘焙。中间网格需要指定位置时填写 spec.assembled_skeletal_mesh_path，使用 save_assets 控制是否保存产物。
	 *
	 * @par MCP input compact_response
	 * Defaults to true for a shorter result in MCP. Use false to see the full execution report when investigating a build. An explicit compact_response in spec takes precedence. / MCP 默认为 true，返回精简结果。排查制作步骤时传 false 可看完整执行报告。若 spec 中已显式设置 compact_response，以其中的值为准。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyCreateVatUnitFromActor(const FString& SpecJson, bool bSaveAssets);

	/**
	 * @brief editor_plan_organize_unit_assets Previews how to organize a unit and its related assets / 预览如何整理单位及其关联资产。
	 * @details An asset adjacent to a unit may be shared by many other units. Following references and using managed roots lets the plan show which files would move with this unit before moving anything. / 单位旁边的文件也可能是别人共用的资产。用引用和受管目录算出移动范围，可以先核对有哪些依赖会跟着这一个单位走。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass unit_path and select the layout with options.style_profile and target_root or target_package_path. Inspect proposed moves and conflicts, optionally limiting which roots participate with managed_roots. / 填写 unit_path，用 options.style_profile 和 target_root 或 target_package_path 选布局。查看拟移动资产和冲突，必要时用 managed_roots 限定参与范围。
	 *
	 * @param[in] UnitPath MCP unit_path. Existing unit or supported Unit Source blueprint. / MCP 的 unit_path，填写已有单位或受支持的单位源蓝图。
	 * @param[in] OptionsJson MCP options. Use style_profile and target_root or target_package_path to select the layout. managed_roots limits participating folders. / MCP 的 options。用 style_profile 和 target_root 或 target_package_path 选择布局，managed_roots 限定参与目录。
	 * @return The resolved layout and per-asset source, destination and checks. / 返回解析后的布局以及每项资产的来源、目标和检查结果。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorPlanOrganizeUnitAssets(const FString& UnitPath, const FString& OptionsJson);

	/**
	 * @brief editor_apply_organize_unit_assets Previews or performs the unit asset moves / 预览或执行单位资产移动。
	 * @details The apply entry calls the same planner and exposes its output when dry_run is true. Its distinct job is running the reviewed AssetTools moves when dry_run is false. / 这个入口调用同一个规划器，dry_run=true 可直接看到规划结果。它独有的职责是在 dry_run=false 时执行符合条件的资产移动。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Pass unit_path and the planner's layout options. Keep options.dry_run=true to review the move list, or set it false to perform the eligible moves. / 填写 unit_path 和规划工具的布局选项。options.dry_run 保持 true 可以审阅移动表，设 false 才实际移动符合条件的资产。
	 *
	 * @param[in] UnitPath MCP unit_path. Existing unit or supported Unit Source blueprint. / MCP 的 unit_path，填写已有单位或受支持的单位源蓝图。
	 * @param[in] OptionsJson MCP options. Use the planner's layout fields. dry_run defaults to true. / MCP 的 options，接受计划接口的布局字段。dry_run 默认 true。
	 * @param[in] bSaveAssets MCP save_assets. Save the changed assets when true. / MCP 的 save_assets，为 true 时保存被修改的资产。
	 * @return The preview plan or executed steps with the actual moved count and failures. / 返回预览计划，或执行步骤、实际移动条数及失败信息。
	 *
	 * @par Review the proposed moves / 核对移动表
	 * Leave options.dry_run=true to see the planned paths, skipped assets and blocked moves. The preview lets the caller see which dependencies will be relocated together with the unit. / options.dry_run 保持 true，查看规划的路径、跳过的资产和受阻的移动项。这样能在执行前核对哪些依赖会跟随单位一起搬迁。
	 *
	 * @par Move the selected assets / 执行移动
	 * Set options.dry_run=false to move eligible assets. A blocked plan is reported before the move loop begins. The result shows which individual moves completed. / 设 options.dry_run=false，执行符合条件的资产移动。计划受阻会在开始移动前报告，执行结果会逐项列出完成情况。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyOrganizeUnitAssets(const FString& UnitPath, const FString& OptionsJson, bool bSaveAssets);

	/**
	 * @brief editor_get_status Shows the MassBattle unit authoring capabilities available in the editor / 查看编辑器可用的 MassBattle 单位制作能力。
	 * @details Profile lookup, VAT baking and organization can be exposed by the same native editor module. This call reports that module's supported operations and version to clients that need to check the editor side. / 配方、VAT 制作和资产整理都由这个原生编辑器模块提供。调用方需要确认编辑器端能力时，这里读取它自报的操作和版本。
	 *
	 * @ProductDocument
	 *
	 * @par Usage / 用法
	 * Call without arguments before choosing a VAT, Actor assembly, profile or asset move operation. Read the authoring capabilities reported by the editor. / 无需传参。选择 VAT、Actor 装配、预设或资产整理工具前，先看编辑器报告的制作能力。
	 *
	 * @return API identity and tools grouped by workflow. / 返回接口身份及按流程分组的工具。
	 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorGetStatus();
};
