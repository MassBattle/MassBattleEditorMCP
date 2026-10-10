// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassBattleEffectAssetMCPApi.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMassBattleEffectAssetMCPApi, Log, All);

/**
 * Low-level effect asset MCP primitives.
 *
 * These tools intentionally do not perform one-click conversion. They provide
 * asset discovery, text inspection, and duplication. Batch FX authoring is
 * intentionally unavailable on the UE 5.6 compatibility branch.
 */
UCLASS()
class MASSBATTLEEDITORMCP_API UMassBattleEffectAssetMCPApi : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetGetApiStatus();

	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetQuery(const FString& QueryJson);

	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetReadSummary(const FString& AssetPath, const FString& OptionsJson);

	/** Deep-inspect a NiagaraSystem by direct property read (UE 5.6-safe, no graph
	 * traversal): emitters + renderers — mesh renderers dump Meshes[] entries
	 * (mesh, binding, LOD mode), MeshIndex/VisibilityTag bindings — and the exposed
	 * user parameters. | 直读属性深查 NiagaraSystem（UE 5.6 安全，不走图遍历）：
	 * emitter 与 renderer——mesh renderer 展开 Meshes[] 条目（网格、绑定、LOD 模
	 * 式）、MeshIndex/VisibilityTag 绑定——以及暴露的用户参数。 */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectNSInspect(const FString& AssetPath);

	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetExportText(const FString& AssetPath, const FString& OptionsJson);

	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectAssetSoftDelete(const FString& AssetPath, const FString& OptionsJson);

	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectDuplicateAsset(const FString& SourceAssetPath, const FString& NewAssetName, const FString& PackagePath, bool bSaveAssets);

	/** Discard only an unsaved in-memory duplicate created by MCP_EffectDuplicateAsset. */
	UFUNCTION(BlueprintCallable, Category = "MassBattleEditorMCP|BatchEffects")
	static FString MCP_EffectDiscardUnsavedDuplicate(const FString& AssetPath);
};
