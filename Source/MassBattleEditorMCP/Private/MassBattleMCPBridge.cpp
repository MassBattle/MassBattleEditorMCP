#include "MassBattleMCPBridge.h"

#include "Async/Async.h"
#include "BatchEffects/MassBattleEffectAssetMCPApi.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "HAL/RunnableThread.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "MassBattleEditorMCP.h"
#include "MassBattleEditorMCPApi.h"
#include "MassBattleMCPServerRunnable.h"
#include "MassBattleProjectileMCPApi.h"
#include "MassBattleUnitEditorMCPApi.h"
#include "MassBattleUnitMCPApi.h"
#include "Mcp/MassBattleEditorCommandRegistry.h"
#include "Mcp/MassBattleEditorOpResult.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SocketSubsystem.h"

bool UMassBattleMCPBridge::bGlobalServerStarted = false;
static FTSTicker::FDelegateHandle GMassBattleMCPRetryTicker;

namespace
{
	FString ErrorJson(const FString& Error)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("success"), false);
		Root->SetStringField(TEXT("error"), Error);

		FString Output;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
		FJsonSerializer::Serialize(Root, Writer);
		return Output;
	}

	/** A flag/argument rejection in the same envelope as a command result: callers branch on
	 *  `code`, so a transport-level error must carry one too. */
	FString ErrorResultJson(const FString& Message)
	{
		const FMassBattleOpResult Result = FMassBattleOpResult::Failure(MassBattleOpCodes::InvalidArgs, Message);
		TSharedPtr<FJsonObject> Root = Result.ToJson();
		Root->SetBoolField(TEXT("success"), false);
		FString Output;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
		FJsonSerializer::Serialize(Root.ToSharedRef(), Writer);
		return Output;
	}

	FString StringParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name, const FString& DefaultValue = TEXT(""))
	{
		FString Value;
		if (Params.IsValid() && Params->TryGetStringField(Name, Value))
		{
			return Value;
		}
		return DefaultValue;
	}

	bool BoolParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name, bool bDefaultValue = false)
	{
		bool bValue = bDefaultValue;
		if (Params.IsValid())
		{
			Params->TryGetBoolField(Name, bValue);
		}
		return bValue;
	}

	int32 IntParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name, int32 DefaultValue = 0)
	{
		int32 Value = DefaultValue;
		if (Params.IsValid())
		{
			Params->TryGetNumberField(Name, Value);
		}
		return Value;
	}

	float FloatParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name, float DefaultValue = 0.0f)
	{
		double Value = DefaultValue;
		if (Params.IsValid())
		{
			Params->TryGetNumberField(Name, Value);
		}
		return static_cast<float>(Value);
	}

	/**
	 * The generic command door: every editor command the MassBattle command registry publishes
	 * (Config.*, Sim.*, Spatial.*, Spawn.*, Damage.*, Debuff.*, Anim.*, Recipes.*, the authoring
	 * families) is reachable without teaching this bridge each id. The tool list is data, not code.
	 */
	TSharedPtr<FJsonObject> CommandDescJson(const FMassBattleCommandDesc& Desc)
	{
		return FMassBattleEditorCommandRegistry::DescribeJson(Desc);
	}

	bool ParseJsonObjectText(const FString& Text, TSharedPtr<FJsonObject>& OutObject)
	{
		OutObject.Reset();
		if (Text.TrimStartAndEnd().IsEmpty()) return true;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		return FJsonSerializer::Deserialize(Reader, OutObject) && OutObject.IsValid();
	}

	FString SerializeJson(const TSharedPtr<FJsonObject>& Root)
	{
		FString Output;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
		FJsonSerializer::Serialize(Root.ToSharedRef(), Writer);
		return Output;
	}

	FString CommandListJson(const FString& OptionsJson)
	{
		TSharedPtr<FJsonObject> Options;
		if (!ParseJsonObjectText(OptionsJson, Options)) return ErrorJson(TEXT("MCP_CommandList: OptionsJson must be an object."));

		FString Panel, Contains;
		if (Options.IsValid())
		{
			Options->TryGetStringField(TEXT("panel"), Panel);
			Options->TryGetStringField(TEXT("contains"), Contains);
		}

		TArray<TSharedPtr<FJsonValue>> Commands;
		for (const FMassBattleCommandDesc& Desc : FMassBattleEditorCommandRegistry::Get().List())
		{
			if (!Panel.IsEmpty() && !Desc.Panel.Equals(Panel, ESearchCase::IgnoreCase)) continue;
			if (!Contains.IsEmpty() && !Desc.Id.Contains(Contains, ESearchCase::IgnoreCase)
				&& !Desc.Summary.Contains(Contains, ESearchCase::IgnoreCase)) continue;
			Commands.Add(MakeShared<FJsonValueObject>(CommandDescJson(Desc)));
		}

		TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("success"), true);
		Root->SetNumberField(TEXT("count"), Commands.Num());
		Root->SetArrayField(TEXT("commands"), Commands);
		return SerializeJson(Root);
	}

	FString CommandDescribeJson(const FString& CommandId)
	{
		const FMassBattleCommandDesc* Desc = FMassBattleEditorCommandRegistry::Get().Find(CommandId);
		if (!Desc)
		{
			return ErrorJson(FString::Printf(TEXT("Unknown command id '%s'."), *CommandId));
		}
		TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetBoolField(TEXT("success"), true);
		Root->SetObjectField(TEXT("command"), CommandDescJson(*Desc));
		return SerializeJson(Root);
	}

	FString CommandInvokeJson(const FString& CommandId, const FString& ArgsJson, const FString& FlagsJson, const FString& RequestId)
	{
		TSharedPtr<FJsonObject> Args;
		if (!ParseJsonObjectText(ArgsJson, Args)) return ErrorResultJson(TEXT("MCP_CommandInvoke: ArgsJson must be a JSON object."));
		TSharedPtr<FJsonObject> Flags;
		if (!ParseJsonObjectText(FlagsJson, Flags)) return ErrorResultJson(TEXT("MCP_CommandInvoke: FlagsJson must be a JSON object."));

		FMassBattleCommandContext Context;
		Context.bRemoteRequest = true;
		Context.OperationId = RequestId;
		Context.Confirm = EMassBattleConfirmPolicy::AutoConfirm;
		if (Flags.IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Flag : Flags->Values)
			{
				if (Flag.Key == TEXT("dryRun"))
				{
					if (!Flag.Value.IsValid() || Flag.Value->Type != EJson::Boolean)
					{
						return ErrorResultJson(TEXT("MCP_CommandInvoke: flags.dryRun must be a boolean."));
					}
					Context.bDryRun = Flag.Value->AsBool();
				}
				else if (Flag.Key == TEXT("confirm"))
				{
					if (!Flag.Value.IsValid() || Flag.Value->Type != EJson::String)
					{
						return ErrorResultJson(TEXT("MCP_CommandInvoke: flags.confirm must be auto, reject or interactive."));
					}
					const FString Confirm = Flag.Value->AsString();
					if (Confirm == TEXT("auto")) Context.Confirm = EMassBattleConfirmPolicy::AutoConfirm;
					else if (Confirm == TEXT("reject")) Context.Confirm = EMassBattleConfirmPolicy::Reject;
					else if (Confirm == TEXT("interactive")) Context.Confirm = EMassBattleConfirmPolicy::Interactive;
					else return ErrorResultJson(TEXT("MCP_CommandInvoke: flags.confirm must be auto, reject or interactive."));
				}
				else if (Flag.Key == TEXT("presentation"))
				{
					if (!Flag.Value.IsValid() || Flag.Value->Type != EJson::String)
					{
						return ErrorResultJson(TEXT("MCP_CommandInvoke: flags.presentation must be silent, normal or show."));
					}
					const FString Presentation = Flag.Value->AsString();
					if (Presentation == TEXT("silent")) Context.Presentation = EMassBattlePresentationMode::Silent;
					else if (Presentation == TEXT("normal")) Context.Presentation = EMassBattlePresentationMode::Normal;
					else if (Presentation == TEXT("show")) Context.Presentation = EMassBattlePresentationMode::Show;
					else return ErrorResultJson(TEXT("MCP_CommandInvoke: flags.presentation must be silent, normal or show."));
				}
				else
				{
					return ErrorResultJson(FString::Printf(TEXT("MCP_CommandInvoke: unknown flags key '%s'."), *Flag.Key));
				}
			}
		}

		const FMassBattleOpResult Result = FMassBattleEditorCommandRegistry::Get().Invoke(CommandId, Args, Context);
		TSharedPtr<FJsonObject> Root = Result.ToJson();
		Root->SetBoolField(TEXT("success"), Result.bOk);
		Root->SetStringField(TEXT("command"), CommandId);
		if (!RequestId.IsEmpty()) Root->SetStringField(TEXT("requestId"), RequestId);
		return SerializeJson(Root);
	}

	FString JsonParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name, const FString& DefaultValue = TEXT("{}"))
	{
		if (!Params.IsValid())
		{
			return DefaultValue;
		}

		FString StringValue;
		if (Params->TryGetStringField(Name, StringValue))
		{
			return StringValue.IsEmpty() ? DefaultValue : StringValue;
		}

		const TSharedPtr<FJsonObject>* ObjectValue = nullptr;
		if (Params->TryGetObjectField(Name, ObjectValue) && ObjectValue && ObjectValue->IsValid())
		{
			FString Output;
			const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
			FJsonSerializer::Serialize(ObjectValue->ToSharedRef(), Writer);
			return Output;
		}

		return DefaultValue;
	}

	// A lost socket cannot cancel game-thread work. Keep a bounded receipt for callers
	// that reconnect to check the outcome, including while the editor is still busy.
	struct FCommandReceipt
	{
		FString Id;
		FString Command;
		FString Result;
		bool bFinished = false;
	};

	FCriticalSection ReceiptLock;
	TArray<FCommandReceipt> Receipts;

	FString CommandReceipt(const FString& RequestId, const FString& Command = FString())
	{
		FScopeLock Lock(&ReceiptLock);
		const FCommandReceipt* Found = Receipts.FindByPredicate([&](const FCommandReceipt& Entry) { return Entry.Id == RequestId; });
		if (!Found && !Command.IsEmpty())
		{
			constexpr int32 MaxReceipts = 64;
			if (Receipts.Num() >= MaxReceipts)
			{
				const int32 Index = Receipts.IndexOfByPredicate([](const FCommandReceipt& Entry) { return Entry.bFinished; });
				if (Index == INDEX_NONE) return ErrorResultJson(TEXT("Too many pending commands. Check operation status first."));
				Receipts.RemoveAt(Index);
			}
			FCommandReceipt& Entry = Receipts.AddDefaulted_GetRef();
			Entry.Id = RequestId;
			Entry.Command = Command;
			return FString();
		}
		TSharedPtr<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("requestId"), RequestId);
		const bool bDuplicate = !Command.IsEmpty();
		Root->SetBoolField(TEXT("success"), Found && !bDuplicate);
		Root->SetStringField(TEXT("code"), bDuplicate ? TEXT("DuplicateRequest") : !Found ? TEXT("OutcomeUnknown") : Found->bFinished ? TEXT("Finished") : TEXT("Pending"));
		if (Found) Root->SetStringField(TEXT("command"), Found->Command);
		if (bDuplicate || !Found)
		{
			Root->SetStringField(TEXT("error"), bDuplicate ? TEXT("Request id already used. Check operation_status.") : TEXT("No retained receipt. Inspect the target before retrying."));
		}
		else if (Found->bFinished)
		{
			TSharedPtr<FJsonObject> Result;
			if (ParseJsonObjectText(Found->Result, Result) && Result.IsValid()) Root->SetObjectField(TEXT("result"), Result);
			else Root->SetBoolField(TEXT("resultOmitted"), true);
		}
		return SerializeJson(Root);
	}

	double GameThreadCommandTimeoutSeconds(const TSharedPtr<FJsonObject>& Params)
	{
		double TimeoutSeconds = 600.0;
		FParse::Value(FCommandLine::Get(), TEXT("MassBattleMCPGameThreadTimeoutSeconds="), TimeoutSeconds);
		if (Params.IsValid())
		{
			Params->TryGetNumberField(TEXT("GameThreadTimeoutSeconds"), TimeoutSeconds);
		}
		return FMath::Clamp(TimeoutSeconds, 30.0, 3600.0);
	}
}

void UMassBattleMCPBridge::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	StartServer();
	GMassBattleMCPRetryTicker = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateWeakLambda(this, [this](float)
		{
			if (!bIsRunning)
			{
				StartServer();
			}
			return true;
		}),
		5.0f);
}

void UMassBattleMCPBridge::Deinitialize()
{
	if (GMassBattleMCPRetryTicker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(GMassBattleMCPRetryTicker);
		GMassBattleMCPRetryTicker.Reset();
	}
	StopServer();
	Super::Deinitialize();
}

void UMassBattleMCPBridge::StartServer()
{
	if (bIsRunning || bGlobalServerStarted)
	{
		return;
	}

	if (!FIPv4Address::Parse(TEXT("127.0.0.1"), ServerAddress))
	{
		UE_LOG(LogMassBattleEditorMCP, Error, TEXT("MassBattle MCP bridge failed to parse server address."));
		return;
	}

	ISocketSubsystem* SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!SocketSubsystem)
	{
		UE_LOG(LogMassBattleEditorMCP, Error, TEXT("MassBattle MCP bridge failed to get socket subsystem."));
		return;
	}

	ListenerSocket = SocketSubsystem->CreateSocket(NAME_Stream, TEXT("MassBattleMCPListener"), false);
	if (!ListenerSocket)
	{
		UE_LOG(LogMassBattleEditorMCP, Error, TEXT("MassBattle MCP bridge failed to create listener socket."));
		return;
	}

	ListenerSocket->SetReuseAddr(true);
	ListenerSocket->SetNonBlocking(true);

	const FIPv4Endpoint Endpoint(ServerAddress, Port);
	if (!ListenerSocket->Bind(*Endpoint.ToInternetAddr()) || !ListenerSocket->Listen(8))
	{
		UE_LOG(LogMassBattleEditorMCP, Error, TEXT("MassBattle MCP bridge failed to listen on %s:%d."), *ServerAddress.ToString(), Port);
		SocketSubsystem->DestroySocket(ListenerSocket);
		ListenerSocket = nullptr;
		return;
	}

	ServerRunnable = new FMassBattleMCPServerRunnable(this, ListenerSocket);
	ServerThread = FRunnableThread::Create(ServerRunnable, TEXT("MassBattleMCPServerThread"), 0, TPri_Normal);
	if (!ServerThread)
	{
		delete ServerRunnable;
		ServerRunnable = nullptr;
		SocketSubsystem->DestroySocket(ListenerSocket);
		ListenerSocket = nullptr;
		return;
	}

	bIsRunning = true;
	bGlobalServerStarted = true;
	UE_LOG(LogMassBattleEditorMCP, Display, TEXT("MassBattle MCP bridge listening on %s:%d."), *ServerAddress.ToString(), Port);
}

void UMassBattleMCPBridge::StopServer()
{
	if (!bIsRunning && !ServerThread && !ListenerSocket)
	{
		return;
	}

	bIsRunning = false;
	bGlobalServerStarted = false;

	if (ServerRunnable)
	{
		ServerRunnable->Stop();
	}

	if (ServerThread)
	{
		ServerThread->WaitForCompletion();
		delete ServerThread;
		ServerThread = nullptr;
	}

	delete ServerRunnable;
	ServerRunnable = nullptr;

	if (ListenerSocket)
	{
		if (ISocketSubsystem* SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			SocketSubsystem->DestroySocket(ListenerSocket);
		}
		ListenerSocket = nullptr;
	}
}

FString UMassBattleMCPBridge::ExecuteCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	const bool bStatus = CommandType == TEXT("MCP_OperationStatus");
	const FString RequestId = bStatus || CommandType == TEXT("MCP_CommandInvoke") ? StringParam(Params, TEXT("RequestId")) : FString();
	if (bStatus) return CommandReceipt(RequestId);
	if (!RequestId.IsEmpty())
	{
		if (RequestId.Len() > 128) return ErrorResultJson(TEXT("RequestId exceeds 128 characters."));
		const FString CommandId = StringParam(Params, TEXT("CommandId"));
		if (CommandId.IsEmpty()) return ErrorResultJson(TEXT("CommandId is required."));
		const FString Rejection = CommandReceipt(RequestId, CommandId);
		if (!Rejection.IsEmpty()) return Rejection;
	}
	auto Execute = [this, CommandType, Params, RequestId]()
	{
		FString Response = InternalExecuteCommand(CommandType, Params);
		if (!RequestId.IsEmpty())
		{
			FScopeLock Lock(&ReceiptLock);
			if (FCommandReceipt* Entry = Receipts.FindByPredicate([&](const FCommandReceipt& Row) { return Row.Id == RequestId; }))
			{
				Entry->bFinished = true;
				if (Response.Len() <= 131072) Entry->Result = Response;
			}
		}
		return Response;
	};
	if (IsInGameThread()) return Execute();

	TPromise<FString> Promise;
	TFuture<FString> Future = Promise.GetFuture();
	AsyncTask(ENamedThreads::GameThread, [Execute = MoveTemp(Execute), Promise = MoveTemp(Promise)]() mutable
	{
		Promise.SetValue(Execute());
	});

	const double TimeoutSeconds = GameThreadCommandTimeoutSeconds(Params);
	if (Future.WaitFor(FTimespan::FromSeconds(TimeoutSeconds)))
	{
		return Future.Get();
	}

	TSharedPtr<FJsonObject> Timeout = MakeShared<FJsonObject>();
	Timeout->SetBoolField(TEXT("success"), false);
	Timeout->SetStringField(TEXT("code"), TEXT("OutcomeUnknown"));
	if (!RequestId.IsEmpty()) Timeout->SetStringField(TEXT("requestId"), RequestId);
	Timeout->SetStringField(TEXT("error"), FString::Printf(
		TEXT("Timed out after %.0f seconds executing command on the game thread: %s. The queued editor task may still complete; read back the target before retrying."),
		TimeoutSeconds,
		*CommandType));
	return SerializeJson(Timeout);
}

FString UMassBattleMCPBridge::InternalExecuteCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("ping"))
	{
		return TEXT("{\"success\":true,\"message\":\"pong\"}");
	}

	if (CommandType == TEXT("MCP_CommandList")) { return CommandListJson(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_CommandDescribe")) { return CommandDescribeJson(StringParam(Params, TEXT("CommandId"))); }
	if (CommandType == TEXT("MCP_CommandInvoke")) return CommandInvokeJson(StringParam(Params, TEXT("CommandId")), JsonParam(Params, TEXT("ArgsJson")), JsonParam(Params, TEXT("FlagsJson")), StringParam(Params, TEXT("RequestId")));

	if (CommandType == TEXT("MCP_UnitGetApiStatus")) { return UMassBattleUnitMCPApi::MCP_UnitGetApiStatus(); }
	if (CommandType == TEXT("MCP_UnitList")) { return UMassBattleUnitMCPApi::MCP_UnitList(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_UnitGet")) { return UMassBattleUnitMCPApi::MCP_UnitGet(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_UnitGetSchema")) { return UMassBattleUnitMCPApi::MCP_UnitGetSchema(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_UnitExport")) { return UMassBattleUnitMCPApi::MCP_UnitExport(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_UnitPlanMergeUpdate")) { return UMassBattleUnitMCPApi::MCP_UnitPlanMergeUpdate(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("UnitDataJson"))); }
	if (CommandType == TEXT("MCP_UnitPreviewDiff")) { return UMassBattleUnitMCPApi::MCP_UnitPreviewDiff(StringParam(Params, TEXT("PlanId"))); }
	if (CommandType == TEXT("MCP_UnitApplyPlan")) { return UMassBattleUnitMCPApi::MCP_UnitApplyPlan(StringParam(Params, TEXT("PlanId")), BoolParam(Params, TEXT("bSaveAssets"), true)); }
	if (CommandType == TEXT("MCP_UnitMergeUpdate")) { return UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("UnitDataJson")), BoolParam(Params, TEXT("bSaveAssets"))); }
	if (CommandType == TEXT("MCP_UnitCreate")) { return UMassBattleUnitMCPApi::MCP_UnitCreate(JsonParam(Params, TEXT("CreateSpecJson")), BoolParam(Params, TEXT("bSaveAssets"), true)); }
	if (CommandType == TEXT("MCP_UnitFindAssets")) { return UMassBattleUnitMCPApi::MCP_UnitFindAssets(JsonParam(Params, TEXT("QueryJson"))); }
	if (CommandType == TEXT("MCP_UnitDeleteSoft")) { return UMassBattleUnitMCPApi::MCP_UnitDeleteSoft(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_UnitDelete")) { return UMassBattleUnitMCPApi::MCP_UnitDelete(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_StyleSummarizeUnits")) { return UMassBattleStyleMCPApi::MCP_StyleSummarizeUnits(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_StylePlanOrganizeUnits")) { return UMassBattleStyleMCPApi::MCP_StylePlanOrganizeUnits(JsonParam(Params, TEXT("OptionsJson"))); }

	if (CommandType == TEXT("MCP_ProjectileGetApiStatus")) { return UMassBattleProjectileMCPApi::MCP_ProjectileGetApiStatus(); }
	if (CommandType == TEXT("MCP_ProjectileList")) { return UMassBattleProjectileMCPApi::MCP_ProjectileList(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_ProjectileQuery")) { return UMassBattleProjectileMCPApi::MCP_ProjectileQuery(JsonParam(Params, TEXT("QueryJson"))); }
	if (CommandType == TEXT("MCP_ProjectileGet")) { return UMassBattleProjectileMCPApi::MCP_ProjectileGet(StringParam(Params, TEXT("ProjectilePath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_ProjectileGetSchema")) { return UMassBattleProjectileMCPApi::MCP_ProjectileGetSchema(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_ProjectileCreate")) { return UMassBattleProjectileMCPApi::MCP_ProjectileCreate(JsonParam(Params, TEXT("CreateSpecJson")), BoolParam(Params, TEXT("bSaveAssets"), true)); }
	if (CommandType == TEXT("MCP_ProjectileWrite")) { return UMassBattleProjectileMCPApi::MCP_ProjectileWrite(StringParam(Params, TEXT("ProjectilePath")), JsonParam(Params, TEXT("PatchJson")), BoolParam(Params, TEXT("bSaveAssets"), true)); }
	if (CommandType == TEXT("MCP_ProjectileValidate")) { return UMassBattleProjectileMCPApi::MCP_ProjectileValidate(StringParam(Params, TEXT("ProjectilePath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_ProjectileDelete")) { return UMassBattleProjectileMCPApi::MCP_ProjectileDelete(StringParam(Params, TEXT("ProjectilePath")), JsonParam(Params, TEXT("OptionsJson"))); }

	if (CommandType == TEXT("MCP_EditorGetStatus")) { return UMassBattleUnitEditorMCPApi::MCP_EditorGetStatus(); }
	if (CommandType == TEXT("MCP_EditorListProfiles")) { return UMassBattleUnitEditorMCPApi::MCP_EditorListProfiles(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EditorGetProfile")) { return UMassBattleUnitEditorMCPApi::MCP_EditorGetProfile(StringParam(Params, TEXT("ProfileType")), StringParam(Params, TEXT("ProfileId"))); }
	if (CommandType == TEXT("MCP_EditorPlanCreateVatUnit")) { return UMassBattleUnitEditorMCPApi::MCP_EditorPlanCreateVatUnit(JsonParam(Params, TEXT("SpecJson"))); }
	if (CommandType == TEXT("MCP_EditorValidateCreateVatUnit")) { return UMassBattleUnitEditorMCPApi::MCP_EditorValidateCreateVatUnit(JsonParam(Params, TEXT("SpecJson"))); }
	if (CommandType == TEXT("MCP_EditorApplyCreateVatUnit")) { return UMassBattleUnitEditorMCPApi::MCP_EditorApplyCreateVatUnit(JsonParam(Params, TEXT("SpecJson")), BoolParam(Params, TEXT("bSaveAssets"))); }
	if (CommandType == TEXT("MCP_EditorPlanCreateVatUnitFromSelection")) { return UMassBattleUnitEditorMCPApi::MCP_EditorPlanCreateVatUnitFromSelection(JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EditorApplyCreateVatUnitFromSelection")) { return UMassBattleUnitEditorMCPApi::MCP_EditorApplyCreateVatUnitFromSelection(JsonParam(Params, TEXT("OptionsJson")), BoolParam(Params, TEXT("bSaveAssets"), true)); }
	if (CommandType == TEXT("MCP_EditorInspectActorAssembly")) { return UMassBattleUnitEditorMCPApi::MCP_EditorInspectActorAssembly(StringParam(Params, TEXT("ActorPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EditorInspectVatAnimation")) { return UMassBattleUnitEditorMCPApi::MCP_EditorInspectVatAnimation(JsonParam(Params, TEXT("SpecJson"))); }
	if (CommandType == TEXT("MCP_EditorPlanCreateVatUnitFromActor")) { return UMassBattleUnitEditorMCPApi::MCP_EditorPlanCreateVatUnitFromActor(JsonParam(Params, TEXT("SpecJson"))); }
	if (CommandType == TEXT("MCP_EditorApplyCreateVatUnitFromActor")) { return UMassBattleUnitEditorMCPApi::MCP_EditorApplyCreateVatUnitFromActor(JsonParam(Params, TEXT("SpecJson")), BoolParam(Params, TEXT("bSaveAssets"), true)); }
	if (CommandType == TEXT("MCP_EditorPlanAddAnimationsToUnit")) { return UMassBattleUnitEditorMCPApi::MCP_EditorPlanAddAnimationsToUnit(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("SpecJson"))); }
	if (CommandType == TEXT("MCP_EditorValidateAddAnimationsToUnit")) { return UMassBattleUnitEditorMCPApi::MCP_EditorValidateAddAnimationsToUnit(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("SpecJson"))); }
	if (CommandType == TEXT("MCP_EditorApplyAddAnimationsToUnit")) { return UMassBattleUnitEditorMCPApi::MCP_EditorApplyAddAnimationsToUnit(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("SpecJson")), BoolParam(Params, TEXT("bSaveAssets"))); }
	if (CommandType == TEXT("MCP_EditorPlanOrganizeUnitAssets")) { return UMassBattleUnitEditorMCPApi::MCP_EditorPlanOrganizeUnitAssets(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EditorApplyOrganizeUnitAssets")) { return UMassBattleUnitEditorMCPApi::MCP_EditorApplyOrganizeUnitAssets(StringParam(Params, TEXT("UnitPath")), JsonParam(Params, TEXT("OptionsJson")), BoolParam(Params, TEXT("bSaveAssets"), true)); }

	if (CommandType == TEXT("MCP_EffectAssetGetApiStatus")) { return UMassBattleEffectAssetMCPApi::MCP_EffectAssetGetApiStatus(); }
	if (CommandType == TEXT("MCP_EffectAssetQuery")) { return UMassBattleEffectAssetMCPApi::MCP_EffectAssetQuery(JsonParam(Params, TEXT("QueryJson"))); }
	if (CommandType == TEXT("MCP_EffectAssetReadSummary")) { return UMassBattleEffectAssetMCPApi::MCP_EffectAssetReadSummary(StringParam(Params, TEXT("AssetPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EffectNSInspect")) { return UMassBattleEffectAssetMCPApi::MCP_EffectNSInspect(StringParam(Params, TEXT("AssetPath"))); }
	if (CommandType == TEXT("MCP_EffectAssetExportText")) { return UMassBattleEffectAssetMCPApi::MCP_EffectAssetExportText(StringParam(Params, TEXT("AssetPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EffectAssetSoftDelete")) { return UMassBattleEffectAssetMCPApi::MCP_EffectAssetSoftDelete(StringParam(Params, TEXT("AssetPath")), JsonParam(Params, TEXT("OptionsJson"))); }
	if (CommandType == TEXT("MCP_EffectDuplicateAsset")) { return UMassBattleEffectAssetMCPApi::MCP_EffectDuplicateAsset(StringParam(Params, TEXT("SourceAssetPath")), StringParam(Params, TEXT("NewAssetName")), StringParam(Params, TEXT("PackagePath")), BoolParam(Params, TEXT("bSaveAssets"))); }
	if (CommandType == TEXT("MCP_EffectDiscardUnsavedDuplicate")) { return UMassBattleEffectAssetMCPApi::MCP_EffectDiscardUnsavedDuplicate(StringParam(Params, TEXT("AssetPath"))); }
	if (CommandType.StartsWith(TEXT("MCP_Niagara")) || CommandType.StartsWith(TEXT("MCP_BatchFx")))
	{
		return ErrorJson(TEXT("UE 5.6 does not expose Niagara MCP or Batch FX MCP because the required Niagara editor APIs are unavailable. Use the UE 5.8 main branch, or contact QQ 3440602831 for paid customization."));
	}

	if (CommandType == TEXT("MCP_DuplicateClassAsset")) { return UMassBattleEditorMCPApi::MCP_DuplicateClassAsset(StringParam(Params, TEXT("SourceClassPath")), StringParam(Params, TEXT("NewClassName")), StringParam(Params, TEXT("PackagePath"))); }
	if (CommandType == TEXT("MCP_SetClassDefaultProperties")) { return UMassBattleEditorMCPApi::MCP_SetClassDefaultProperties(StringParam(Params, TEXT("TargetClassPath")), StringParam(Params, TEXT("AgentMeshPath")), StringParam(Params, TEXT("NiagaraSystemPath")), IntParam(Params, TEXT("SubType")), BoolParam(Params, TEXT("bSaveAssets"))); }

	return ErrorJson(FString::Printf(TEXT("Unknown MassBattle MCP command: %s"), *CommandType));
}
