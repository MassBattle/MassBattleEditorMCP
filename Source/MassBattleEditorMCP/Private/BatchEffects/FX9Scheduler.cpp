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

static FAutoConsoleCommand FX9Scheduler(TEXT("MBF.CreateFX9Scheduler"), TEXT("Usage: MBF.CreateFX9Scheduler <TargetFolder> [AssetName]"), FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
{
	const FString Folder = Args[0], Name = Args.Num() > 1 ? Args[1] : TEXT("NM_BurstFxSpawnFromNDC_FX9");
	auto* Original = LoadObject<UNiagaraScript>(nullptr, TEXT("/MassBattle/Core/FxRenderer/NS_Modules/NM_BurstFxSpawnFromNDC.NM_BurstFxSpawnFromNDC"));
	auto* Script = CastChecked<UNiagaraScript>(FAssetToolsModule::GetModule().Get().DuplicateAsset(Name, Folder, Original));
	auto* Source = CastChecked<UNiagaraScriptSource>(Script->GetLatestSource());
	TArray<UNiagaraNodeFunctionCall*> Calls;
	Source->NodeGraph->GetNodesOfClass(Calls);
	for (auto* Call : Calls)
	{
		if (Call->Signature.Name != TEXT("SpawnConditional") || !Call->FindPin(TEXT("SubType"), EGPD_Input)) continue;
		auto* Style = Call->FindPin(TEXT("Style"), EGPD_Input);
		Call->Modify();
		Style->BreakAllPinLinks();
		Call->RemovePin(Style);
		Call->Signature.Inputs.RemoveAll([](const FNiagaraVariable& V) { return V.GetName() == TEXT("Style"); });
		Source->NodeGraph->NotifyGraphChanged();
		Script->MarkPackageDirty();
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		UPackage::SavePackage(Script->GetOutermost(), Script, *FPackageName::LongPackageNameToFilename(Folder / Name, FPackageName::GetAssetPackageExtension()), SaveArgs);
		return;
	}
}));
