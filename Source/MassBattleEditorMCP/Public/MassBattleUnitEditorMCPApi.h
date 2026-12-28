// Copyright (c) 2025-2026 Winyunq. All rights reserved.
/**
 * @file
 * @brief 定义 Actor 装配检查与 Actor 到 Mass VAT 单位的直通转换 MCP 接口。
 * @details 仅保留 Actor 装配检查与 Actor 直通转换两项公开 MCP 工具，以及底层 VAT 烘焙/来源装配函数，移除所有历史猜想、目录整理与多步规划包装接口。
**/
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleEditorVatSource.h"
#include "MassBattleUnitEditorMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleUnitEditorMCPApi, Log, All);

class UMassBattleATTDataAsset;

/**
 * @brief Actor 装配检查与 Actor 到 Mass 单位的直通转换工具集。
 * @details 所有项目路径与命名约定由全局 Style 配置提供，接口本身不做路径猜测或自动目录整理。
**/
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
	 * @brief 检查 Actor 蓝图或关卡 Actor 的骨骼部件、静态部件、材质与挂点装配结构。
	 * @param ActorPath 目标 Actor 蓝图路径或资产对象路径。
	 * @param OptionsJson 可选检查选项 JSON 字符串。
	 * @pre ActorPath 指向有效的可加载 Actor 蓝图或资产。
	 * @post 不修改任何资产，仅返回装配结构描述。
	 * @return 包含组件层级、骨骼、挂点与材质信息的 JSON 字符串。
	**/
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorInspectActorAssembly(const FString& ActorPath, const FString& OptionsJson);

	/**
	 * @brief 将 Actor 装配结果组装为可动画骨骼网格并直接生成对应的 Mass VAT 单位资产。
	 * @param SpecJson 包含源 Actor、输出目标路径与动画序列清单的完整规范 JSON 字符串。
	 * @param bSaveAssets 为 true 时将生成的资产落盘保存。
	 * @pre SpecJson 由调用方提供完整显式路径与动画输入；全局 Style 配置位于 <ProjectDir>/Config/MassBattleUnitStyles/。
	 * @post 按输入规范直接生成并可选保存组装网格、VAT 烘焙资产与 Mass 单位资产。
	 * @return 包含生成资产路径与执行结果的 JSON 字符串。
	**/
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|UnitEditor")
	static FString MCP_EditorApplyCreateVatUnitFromActor(const FString& SpecJson, bool bSaveAssets = true);

private:
	static FString MCP_EditorPlanCreateVatUnit(const FString& SpecJson);
	static FString MCP_EditorValidateCreateVatUnit(const FString& SpecJson);
	static FString MCP_EditorApplyCreateVatUnit(const FString& SpecJson, bool bSaveAssets = false);
	static FString MCP_EditorPlanCreateVatUnitFromActor(const FString& SpecJson);
};
