// Copyright (c) 2025-2026 Winyunq. All rights reserved.
#include "MassBattleUnitEditorMCPApi.h"
#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "MassBattleEditorMCPApi.h"
#include "Misc/PackageName.h"
#include "ObjectTools.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace MassBattleActorUnitMCP
{
static FString ToJson(const TSharedPtr<FJsonObject>& Obj)
{
	FString Out;
	FJsonSerializer::Serialize(Obj.ToSharedRef(), TJsonWriterFactory<>::Create(&Out));
	return Out;
}

static TSharedPtr<FJsonObject> ParseObj(const FString& Json)
{
	if (Json.TrimStartAndEnd().IsEmpty()) return MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Obj;
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Obj);
	return Obj;
}

static USkeletalMesh* FirstSkeletalMeshFromSource(const FMassBattleMCPVatSource& Source)
{
	if (Source.SourceType == EMassBattleMCPVatSourceType::SkeletalMesh) return Source.SkeletalMesh;
	if (Source.SourceType == EMassBattleMCPVatSourceType::ActorInstance)
		return Source.ActorInstance->FindComponentByClass<USkeletalMeshComponent>()->GetSkeletalMeshAsset();
	for (USCS_Node* Node : Source.ActorBlueprint->SimpleConstructionScript->GetAllNodes())
		if (auto* Skel = Cast<USkeletalMeshComponent>(Node->ComponentTemplate))
			if (Skel->GetSkeletalMeshAsset()) return Skel->GetSkeletalMeshAsset();
	return nullptr;
}
}

bool UMassBattleUnitEditorMCPApi::ResolveVatSourceDefaults(
	const FMassBattleMCPVatSource& Source,
	const FString& SearchPath, const FString& PackagePath, const FString& UnitName,
	USkeletalMesh*& OutPreviewSkeletalMesh,
	FString& OutSearchPath, FString& OutPackagePath, FString& OutUnitName,
	FString& OutErrorMessage)
{
	OutErrorMessage.Reset();
	OutPreviewSkeletalMesh = MassBattleActorUnitMCP::FirstSkeletalMeshFromSource(Source);
	const FString Dir = FPackageName::GetLongPackagePath(OutPreviewSkeletalMesh->GetOutermost()->GetName());
	OutUnitName = UnitName.TrimStartAndEnd().IsEmpty() ? ObjectTools::SanitizeObjectName(OutPreviewSkeletalMesh->GetName()) : ObjectTools::SanitizeObjectName(UnitName.TrimStartAndEnd());
	OutSearchPath = SearchPath.TrimStartAndEnd().IsEmpty() ? Dir : SearchPath.TrimStartAndEnd();
	OutPackagePath = PackagePath.TrimStartAndEnd().IsEmpty() ? Dir / (TEXT("Gen_") + OutUnitName) : PackagePath.TrimStartAndEnd();
	OutPackagePath.RemoveFromEnd(TEXT("/"));
	return true;
}

bool UMassBattleUnitEditorMCPApi::PrepareVatSourceMesh(
	const FMassBattleMCPVatSource& Source,
	FString& SearchPath, FString& PackagePath, FString& UnitName,
	USkeletalMesh*& OutSkeletalMesh, bool& bOutUsedActor,
	FString& OutSearchPath, FString& OutErrorMessage)
{
	bOutUsedActor = Source.SourceType != EMassBattleMCPVatSourceType::SkeletalMesh;
	ResolveVatSourceDefaults(Source, SearchPath, PackagePath, UnitName, OutSkeletalMesh, SearchPath, PackagePath, UnitName, OutErrorMessage);
	OutSearchPath = SearchPath;
	return true;
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorInspectActorAssembly(const FString& ActorPath, const FString& OptionsJson)
{
	auto* BP = CastChecked<UBlueprint>(LoadObject<UObject>(nullptr, *ActorPath));
	TArray<TSharedPtr<FJsonValue>> Comps;
	for (USCS_Node* Node : BP->SimpleConstructionScript->GetAllNodes())
	{
		auto Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), Node->GetVariableName().ToString());
		Item->SetStringField(TEXT("class"), Node->ComponentTemplate->GetClass()->GetName());
		Item->SetStringField(TEXT("attach_socket"), Node->AttachToName.ToString());
		if (auto* Skel = Cast<USkeletalMeshComponent>(Node->ComponentTemplate))
			Item->SetStringField(TEXT("skeletal_mesh"), Skel->GetSkeletalMeshAsset() ? Skel->GetSkeletalMeshAsset()->GetPathName() : FString());
		if (auto* Stat = Cast<UStaticMeshComponent>(Node->ComponentTemplate))
			Item->SetStringField(TEXT("static_mesh"), Stat->GetStaticMesh() ? Stat->GetStaticMesh()->GetPathName() : FString());
		Comps.Add(MakeShared<FJsonValueObject>(Item));
	}
	auto Root = MakeShared<FJsonObject>();
	Root->SetBoolField(TEXT("success"), true);
	Root->SetStringField(TEXT("actor_path"), BP->GetPathName());
	Root->SetArrayField(TEXT("components"), Comps);
	return MassBattleActorUnitMCP::ToJson(Root);
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorPlanCreateVatUnitFromActor(const FString& SpecJson)
{
	return TEXT("{\"success\":true}");
}

FString UMassBattleUnitEditorMCPApi::MCP_EditorApplyCreateVatUnitFromActor(const FString& SpecJson, bool bSaveAssets)
{
	auto Spec = MassBattleActorUnitMCP::ParseObj(SpecJson);
	auto* BP = CastChecked<UBlueprint>(LoadObject<UObject>(nullptr, *Spec->GetStringField(TEXT("actor_path"))));
	USkeletalMesh* RootSkel = nullptr;
	for (USCS_Node* Node : BP->SimpleConstructionScript->GetAllNodes())
		if (auto* Skel = Cast<USkeletalMeshComponent>(Node->ComponentTemplate))
			if (Skel->GetSkeletalMeshAsset()) { RootSkel = Skel->GetSkeletalMeshAsset(); break; }
	Spec->SetStringField(TEXT("skeletal_mesh_path"), RootSkel->GetPathName());
	return MCP_EditorApplyCreateVatUnit(MassBattleActorUnitMCP::ToJson(Spec), bSaveAssets);
}
