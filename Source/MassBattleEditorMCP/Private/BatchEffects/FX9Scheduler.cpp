#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraGraph.h"
#include "NiagaraNodeFunctionCall.h"
#include "EdGraph/EdGraphPin.h"
#include "HAL/IConsoleManager.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "UObject/SavePackage.h"
#include "Misc/PackageName.h"

static FAutoConsoleCommand FX9Scheduler(TEXT("MBF.CreateFX9Scheduler"), TEXT("Create a subtype-only NDC spawn module for FX9"), FConsoleCommandDelegate::CreateLambda([]()
{
 const FString Folder = TEXT("/Game/RTS70/BatchedFX9_V2/Modules");
 const FString Name = TEXT("NM_BurstFxSpawnFromNDC_FX9");
 if (FPackageName::DoesPackageExist(Folder / Name)) return;
 auto* Original = LoadObject<UNiagaraScript>(nullptr,TEXT("/MassBattle/Core/FxRenderer/NS_Modules/NM_BurstFxSpawnFromNDC.NM_BurstFxSpawnFromNDC"));
 if (!Original) return;
 auto* Script = Cast<UNiagaraScript>(FAssetToolsModule::GetModule().Get().DuplicateAsset(Name,Folder,Original));
 auto* Source = Script ? Cast<UNiagaraScriptSource>(Script->GetLatestSource()) : nullptr;
 if (!Source || !Source->NodeGraph || Source->GetOutermost()!=Script->GetOutermost()) return;
 TArray<UNiagaraNodeFunctionCall*> Calls;
 Source->NodeGraph->GetNodesOfClass(Calls);
 for (auto* Call:Calls)
 {
  if (Call->Signature.Name!=TEXT("SpawnConditional") || !Call->FindPin(TEXT("SubType"),EGPD_Input)) continue;
  auto* Style=Call->FindPin(TEXT("Style"),EGPD_Input);
  if (!Style) return;
  Call->Modify();
  Style->BreakAllPinLinks();
  Call->RemovePin(Style);
  Call->Signature.Inputs.RemoveAll([](const FNiagaraVariable& V){return V.GetName()==TEXT("Style");});
  Source->NodeGraph->NotifyGraphChanged();
  Script->MarkPackageDirty();
  FSavePackageArgs Args;
  Args.TopLevelFlags=RF_Public|RF_Standalone;
  auto Filename=FPackageName::LongPackageNameToFilename(Folder/Name,FPackageName::GetAssetPackageExtension());
  bool Saved=UPackage::SavePackage(Script->GetOutermost(),Script,*Filename,Args);
  UE_LOG(LogTemp,Display,TEXT("FX9 subtype-only scheduler saved=%d"),Saved);
  return;
 }
}));

