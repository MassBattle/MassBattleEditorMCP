// Copyright (c) 2026 Winyunq. All rights reserved.
/**
 * @file
 * @brief 定义编辑器侧单位源蓝图基类 AMassBattleUnitSource 及其导出配置。
 * @details 作为任意 Actor 到 Mass 单位的所见即所得中转层：蓝图内装配的内容即最终导出的 Mass 单位内容，导出阶段不做猜测与隐式篡改。
**/
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Engine/DeveloperSettings.h"
#include "Engine/EngineTypes.h"
#include "MassBattleUnitSource.generated.h"

class UMassBattleAgentConfigDataAsset;
class UMassBattleATTDataAsset;
class UStaticMeshComponent;
class UArrowComponent;
class UMaterialInterface;
class UTexture2D;
class UNiagaraSystem;
class UBlueprint;

/** Shared editor export defaults; per-source ExportPath takes precedence. */
UCLASS(Config=Editor, DefaultConfig, meta=(DisplayName="MassBattle Unit Export"))
class MASSBATTLEEDITORMCP_API UMassBattleUnitSourceSettings : public UDeveloperSettings
{
	GENERATED_BODY()
public:
	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
	UPROPERTY(Config, EditAnywhere, Category="Export", meta=(LongPackageName))
	FString ExportRoot = TEXT("/Game/Units");

	UPROPERTY(Config, EditAnywhere, Category="Export|Templates")
	TSoftObjectPtr<UNiagaraSystem> NiagaraSystemTemplate = TSoftObjectPtr<UNiagaraSystem>(FSoftObjectPath(TEXT("/Game/Unit/Shared/Renderer/HealthBars/NS_RTS_AgentTemplate.NS_RTS_AgentTemplate")));

	UPROPERTY(Config, EditAnywhere, Category="Export|Templates")
	TSoftObjectPtr<UBlueprint> RendererBlueprintTemplate = TSoftObjectPtr<UBlueprint>(FSoftObjectPath(TEXT("/MassBattle/Core/AgentRenderer/BP_AgentRenderer_Template.BP_AgentRenderer_Template")));

	UPROPERTY(Config, EditAnywhere, Category="Export|Templates")
	TSoftObjectPtr<UMaterialInterface> VATMasterMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/MassBattle/Core/AgentRenderer/VAT/M_VATMaster.M_VATMaster")));

	UPROPERTY(Config, EditAnywhere, Category="Export|Templates")
	FString HealthBarPolicyPath = TEXT("MassBattleDataEditor/health_bar_policy.json");
};

/** Blueprint asset containing source configuration; never a runtime Mass unit. */
UCLASS(Blueprintable)
class MASSBATTLEEDITORMCP_API AMassBattleUnitSource : public AActor
{
	GENERATED_BODY()
public:
	AMassBattleUnitSource();
	virtual bool IsEditorOnly() const override { return true; }
	virtual void PostInitProperties() override;
	virtual void BeginDestroy() override;
	virtual void OnConstruction(const FTransform& Transform) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Geometry")
	TObjectPtr<class UChildActorComponent> Model;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Geometry")
	TObjectPtr<UStaticMeshComponent> Body;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Geometry")
	TObjectPtr<UStaticMeshComponent> Turret;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Geometry")
	TObjectPtr<UStaticMeshComponent> Barrel;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Markers")
	TObjectPtr<UArrowComponent> TurretPivot;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Markers")
	TObjectPtr<UArrowComponent> BarrelPivot;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Source Markers")
	TObjectPtr<UArrowComponent> Muzzle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Source Animation")
	TObjectPtr<UMassBattleATTDataAsset> VATData;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Source Animation", meta=(UseComponentPicker, AllowAnyActor))
	FComponentReference VATDriver;
	/** Clip-name token rules per animation bucket (idle/move/attack/death/hit/fall/appear), comma-separated; persisted on this Source Actor so Update needs no external JSON. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Source Animation")
	TMap<FName, FString> AnimationBuckets;

	/** Material reads the shared minimap team buffer; PreviewTeamIndex selects the preview team. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Team Color")
	TObjectPtr<UMaterialInterface> TeamMaterial;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Team Color")
	TObjectPtr<UTexture2D> TeamMask;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Team Color", meta=(ClampMin="0", ClampMax="1023"))
	int32 PreviewTeamIndex = 1;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Team Color", meta=(ClampMin="0", ClampMax="1"))
	float TeamTintStrength = 1.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Team Color")
	bool bPreviewTeamColor = false;
	UFUNCTION(BlueprintCallable, Category="Team Color", meta=(DisplayName="Apply Team Color"))
	void ApplyTeamColor();
	UFUNCTION(BlueprintCallable, Category="Team Color", meta=(DisplayName="Show Original Color"))
	void ShowOriginalColor();

	UPROPERTY(EditAnywhere, Instanced, BlueprintReadOnly, Category="Unit", meta=(ShowOnlyInnerProperties, NoClear))
	TObjectPtr<UMassBattleAgentConfigDataAsset> UnitData;

	/** Full output package name, e.g. /Game/Units/DA_Tank. Empty uses export defaults. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Export", meta=(LongPackageName))
	FString ExportPath;

	/** Per-unit template overrides; empty inherits from UMassBattleUnitSourceSettings. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Export|Templates")
	TSoftObjectPtr<UNiagaraSystem> NiagaraSystemTemplateOverride;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Export|Templates")
	TSoftObjectPtr<UBlueprint> RendererBlueprintTemplateOverride;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Export|Templates")
	TSoftObjectPtr<UMaterialInterface> VATMasterMaterialOverride;


	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Export")
	TObjectPtr<UMassBattleAgentConfigDataAsset> ExportedUnit;

	UPROPERTY(VisibleAnywhere, Category="Export", meta=(MultiLine))
	FString LastReport;

	/**
	 * @brief 将当前 BP_Source 的全部配置与装配结果原封不动 1:1 导出至 ExportedUnit。
	 * @pre 本蓝图的网格、挂点标记、UnitData 与 ExportPath 已处于目标终态。
	 * @post ExportedUnit 全量同步为当前 UnitData 状态并更新 LastReport。
	**/
	UFUNCTION(BlueprintCallable, Category="Export", meta=(DisplayName="Update"))
	void Update();

	UFUNCTION(BlueprintCallable, Category="Export", meta=(DisplayName="Destroy"))
	void DestroySource();

	static AMassBattleUnitSource* Resolve(UObject* Object);
	static void RegisterDetails(bool bRegister);
	UObject* GetSourceAsset() const;

private:
	bool ConfirmDestroyUnit() const;
	void AddAssociatedUnitToDeletion(const TArray<UObject*>& Objects, TSet<UObject*>& ExtraObjects);
	void ApplyPreviewMaterial();
	void RefreshSourcePreview();
	friend class UMassBattleUnitMCPApi;
};
