import asyncio
import json
import logging
import os
import sys
from contextlib import asynccontextmanager
from typing import Any, AsyncIterator, Dict, Literal, Optional
from uuid import uuid4

from mcp.server.fastmcp import FastMCP

from mcp_config import COMMAND_TIMEOUT, CONNECT_TIMEOUT, UNREAL_HOST, UNREAL_PORT
from massbattle_discovery import Discovery
from massbattle_workflows import run_recipe

try:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
except Exception:
    pass

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s - %(name)s - %(levelname)s - %(message)s",
    handlers=[logging.FileHandler("massbattle_mcp_server.log")],
)
logger = logging.getLogger("MassBattleMcpServer")

# Optional server-wide presentation default: silent keeps commands out of the user's editor,
# show makes them reveal panels and assets, normal is the editor's own behaviour. A per-call
# presentation flag always wins.
_DEFAULT_PRESENTATION = os.environ.get("MASSBATTLE_MCP_PRESENTATION", "").strip().lower() or None


def _json_arg(value: Any, default: str = "{}") -> str:
    if value is None:
        return default
    if isinstance(value, str):
        return value if value.strip() else default
    return json.dumps(value, ensure_ascii=False)


def _json_arg_with_defaults(value: Any, defaults: Dict[str, Any]) -> str:
    if value is None:
        return json.dumps(defaults, ensure_ascii=False)
    if isinstance(value, dict):
        merged = dict(defaults)
        merged.update(value)
        return json.dumps(merged, ensure_ascii=False)
    if isinstance(value, str):
        if not value.strip():
            return json.dumps(defaults, ensure_ascii=False)
        try:
            parsed = json.loads(value)
        except Exception:
            return value
        if isinstance(parsed, dict):
            merged = dict(defaults)
            merged.update(parsed)
            return json.dumps(merged, ensure_ascii=False)
        return value
    return _json_arg(value)


class UnrealConnection:
    async def send_command(self, command: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        try:
            # Bound the entire exchange, even if chunks keep arriving.
            return await asyncio.wait_for(self._exchange(command, params), CONNECT_TIMEOUT + COMMAND_TIMEOUT)
        except asyncio.TimeoutError:
            return {"success": False, "code": "OutcomeUnknown", "command": command,
                    "error": "Editor response deadline exceeded. Check the outcome before retrying."}

    async def _exchange(self, command: str, params: Optional[Dict[str, Any]]) -> Dict[str, Any]:
        try:
            reader, writer = await asyncio.wait_for(
                asyncio.open_connection(UNREAL_HOST, UNREAL_PORT),
                timeout=CONNECT_TIMEOUT,
            )
        except Exception as exc:
            return {
                "success": False,
                "code": "NotSent",
                "error": f"Could not connect to MassBattleEditorMCP bridge at {UNREAL_HOST}:{UNREAL_PORT}: {exc}",
            }

        try:
            message = json.dumps({"command": command, "params": params or {}}, ensure_ascii=False)
            writer.write(message.encode("utf-8") + b"\0")
            await writer.drain()
            if writer.can_write_eof():
                writer.write_eof()

            chunks = []
            while True:
                chunk = await reader.read(4096)
                if not chunk:
                    break
                if b"\0" in chunk:
                    chunks.append(chunk[: chunk.find(b"\0")])
                    break
                chunks.append(chunk)

            payload = b"".join(chunks).decode("utf-8")
            if not payload:
                return {"success": False, "code": "OutcomeUnknown", "error": "Empty response. Outcome unknown. Inspect the target. Do not resubmit."}
            return json.loads(payload)
        except Exception as exc:
            logger.exception("MassBattle MCP command failed: %s", command)
            return {"success": False, "code": "OutcomeUnknown", "error": str(exc) or type(exc).__name__,
                    "command": command, "recovery": "The editor may still finish. Do not retry until the outcome is known."}
        finally:
            writer.close()
            try:
                await asyncio.wait_for(writer.wait_closed(), timeout=CONNECT_TIMEOUT)
            except Exception:
                pass


_unreal_connection: Optional[UnrealConnection] = None


def get_connection() -> UnrealConnection:
    global _unreal_connection
    if _unreal_connection is None:
        _unreal_connection = UnrealConnection()
    return _unreal_connection


@asynccontextmanager
async def server_lifespan(server: FastMCP) -> AsyncIterator[Dict[str, Any]]:
    get_connection()
    yield {}


mcp = FastMCP("MassBattleEditorMCP", lifespan=server_lifespan)
_discovery = Discovery()
_recipe_lock = asyncio.Lock()


def _unavailable_on_legacy_engine():
    """Keep implementation helpers importable without registering unsupported MCP tools."""

    def decorator(function):
        return function

    return decorator


@mcp.tool()
async def massbattle_ping() -> Dict[str, Any]:
    """Check whether the Unreal MassBattleEditorMCP bridge is reachable."""
    return await get_connection().send_command("ping")


@mcp.tool()
async def command_list(panel: str = "", contains: str = "") -> Dict[str, Any]:
    """List every MassBattle editor command with its arguments (the live command registry manifest).

    Prefer command_search for task discovery. Use this full manifest to enumerate Config.* (config asset read/write and
    the intent catalog), Sim.* (session, entity reads), Spatial.Query, Spawn.Batch, Damage.Apply,
    Debuff.List, Anim.* (montage/aim/look), Recipes.* (executable recipes), plus the authoring
    families. Filter by panel (e.g. Sim, Spatial, Anim) or a substring of the id/summary. The
    returned args carry name/type/required/default/doc; the contract lives in
    Docs/Design/SimCommandSurface.md and Docs/Design/ConfigCommandSurface.md.
    """
    options: Dict[str, Any] = {}
    if panel:
        options["panel"] = panel
    if contains:
        options["contains"] = contains
    return await get_connection().send_command("MCP_CommandList", {"OptionsJson": json.dumps(options)})


@mcp.tool()
async def command_describe(command_id: str) -> Dict[str, Any]:
    """Describe one MassBattle editor command by id, exactly as command_list reports it."""
    return await get_connection().send_command("MCP_CommandDescribe", {"CommandId": command_id})


@mcp.tool()
async def command_invoke(command_id: str, args: Any = None, flags: Any = None, request_id: str = "",
                         background: bool = False) -> Dict[str, Any]:
    """Invoke one MassBattle editor command and return its structured result.

    args is the command's JSON object (see command_describe). flags is an optional JSON object:
    {"dryRun": true} plans without writing; {"confirm": "auto"|"reject"|"interactive"} answers
    dialogs (default auto); {"presentation": "silent"|"normal"|"show"} decides what the editor
    shows while the command runs. silent suppresses dialogs, progress windows, tab/selection/focus
    changes (the command may still block the game thread; it does not become asynchronous); show
    keeps the normal UI and then reveals the affected panel and assets; normal is the default.
    The response mirrors FMassBattleOpResult: success, ok, code, message, outputs and data. Branch
    on code, not message. Sim.Step is asynchronous: poll the same valid world until stepPending
    is false, userPaused is true and tick >= targetTick. Use a fresh request_id (auto-generated
    by default) for operation_status if the connection drops. Never blindly retry an unknown write.
    For Creator.BakeStandard or Creator.BakeComposite only, background=true returns Pending after
    queueing on the game thread. Choose a unique request_id before sending. Poll operation_status
    with that ID until Finished and inspect result.success. Disconnecting does not cancel a bake.
    """
    if not isinstance(background, bool) or background and command_id not in ("Creator.BakeStandard", "Creator.BakeComposite"):
        return {"success": False, "code": "InvalidArgs",
                "error": "background must be boolean and can only be enabled for Creator.BakeStandard or Creator.BakeComposite."}
    request_id = request_id or uuid4().hex
    if not request_id.strip() or len(request_id) > 128:
        return {"success": False, "code": "InvalidArgs", "error": "Use a non-blank request_id up to 128 characters."}
    if _DEFAULT_PRESENTATION:
        if flags is None:
            flags = {"presentation": _DEFAULT_PRESENTATION}
        elif isinstance(flags, dict):
            flags = dict(flags)
            flags.setdefault("presentation", _DEFAULT_PRESENTATION)
        elif isinstance(flags, str) and flags.strip():
            try:
                parsed = json.loads(flags)
            except json.JSONDecodeError:
                parsed = None
            if isinstance(parsed, dict):
                parsed.setdefault("presentation", _DEFAULT_PRESENTATION)
                flags = parsed
    params = {"CommandId": command_id, "ArgsJson": _json_arg(args), "FlagsJson": _json_arg(flags), "RequestId": request_id}
    if background:
        params["Background"] = True
    result = await get_connection().send_command("MCP_CommandInvoke", params)
    result.setdefault("requestId", request_id)
    if result.get("code") == "OutcomeUnknown":
        result["safeToRetry"] = False
        result["recovery"] = "Poll operation_status with this requestId. Inspect the target if the receipt is missing. Do not resubmit."
    return result


@mcp.tool()
async def operation_status(request_id: str) -> Dict[str, Any]:
    """Check a command_invoke receipt without re-executing it. Pending includes the latest stage,
    updatedAt and observed savedPackages during background baking. Finished means invocation returned.
    Inspect result.success and any async state. The editor keeps 64 recent receipts in memory.
    After eviction, restart or resultOmitted, inspect the target and do not resubmit an unknown write.
    """
    if not request_id.strip() or len(request_id) > 128:
        return {"success": False, "code": "InvalidArgs", "error": "Use a non-blank request_id up to 128 characters."}
    result = await get_connection().send_command("MCP_OperationStatus", {"RequestId": request_id})
    result.setdefault("requestId", request_id)
    if result.get("code") == "OutcomeUnknown":
        result["safeToRetry"] = False
        result["recovery"] = "Check the original receipt and inspect the target assets. Do not resubmit the command."
    return result


@mcp.tool()
async def command_search(query: str, target: str = "", limit: int = 5, mode: str = "auto",
                         refresh: bool = False) -> Dict[str, Any]:
    """Start here for MassBattle tasks. Search by natural language (English or Chinese), command id
    or field path, e.g. 'move speed', 'Move.XY.MoveSpeed', 'render band'. Optionally supply target
    (AgentConfig, Projectile, Loot, Creator, etc.) and mode auto/read/write. Returns ranked live
    commands, configuration intents, workflows and dedicated MCP tools. No changes are applied.
    Fill missing inputs in the suggested call and consult command_describe before writing.
    Look for followUp after an authorized bake. Preview with dryRun before writing. For example,
    search for 'bake prepared ATT', 'bone trace', 'mesh attachment' or 'inspect cloth binding'.
    Limit 1..10. Refresh after editor changes or wait up to 60 seconds for catalog expiry.
    """
    return await _discovery.search(command_list, command_invoke, mcp.list_tools,
                                   query, target, limit, mode, refresh)


@mcp.tool()
async def recipe_run(recipe_id: str, params: Optional[Dict[str, Any]] = None, world_path: str = "",
                     execute: bool = False, timeout_seconds: float = 60) -> Dict[str, Any]:
    """Preview a reviewed simulation recipe from Recipes.List. Set execute=true only to change a
    live game world. Supply world_path from Sim.Status to pin the target. Runs silent, waits for steps,
    binds entity handles and checks assertions. Stops on first failure without rollback. The response
    includes effects and up to ten entries per array per step. Deadline is 0..600 seconds exclusive of 0.
    """
    if execute and _recipe_lock.locked():
        return {"success": False, "code": "RecipeBusy", "error": "Another simulation recipe is active."}
    if execute:
        async with _recipe_lock:
            return await run_recipe(command_invoke, recipe_id, params or {}, world_path, True, timeout_seconds)
    return await run_recipe(command_invoke, recipe_id, params or {}, world_path, False, timeout_seconds)


@mcp.tool()
async def unit_get_api_status() -> Dict[str, Any]:
    """List Unit MCP API capabilities from Unreal."""
    return await get_connection().send_command("MCP_UnitGetApiStatus")


@mcp.tool()
async def unit_list(options: Any = None) -> Dict[str, Any]:
    """List MassBattle unit config assets."""
    return await get_connection().send_command("MCP_UnitList", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def unit_get(unit_path: str, options: Any = None) -> Dict[str, Any]:
    """Read a MassBattle unit config asset."""
    return await get_connection().send_command(
        "MCP_UnitGet",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def unit_get_schema(options: Any = None) -> Dict[str, Any]:
    """Read editable MassBattle unit schema information."""
    return await get_connection().send_command("MCP_UnitGetSchema", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def unit_export(options: Any = None) -> Dict[str, Any]:
    """Export a compact MassBattle unit balance table to JSON or CSV."""
    return await get_connection().send_command("MCP_UnitExport", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def unit_write(unit_path: str, unit_data: Any, save_assets: bool = True) -> Dict[str, Any]:
    """Union-write partial MassBattle unit data to an existing unit."""
    return await get_connection().send_command(
        "MCP_UnitMergeUpdate",
        {"UnitPath": unit_path, "UnitDataJson": _json_arg(unit_data), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def unit_create(create_spec: Any, save_assets: bool = True) -> Dict[str, Any]:
    """Create a MassBattle unit from the default or specified template."""
    return await get_connection().send_command(
        "MCP_UnitCreate",
        {"CreateSpecJson": _json_arg(create_spec), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def unit_delete(unit_path: str, options: Any = None) -> Dict[str, Any]:
    """Delete or soft-delete a MassBattle unit; options default to dry_run=true."""
    return await get_connection().send_command(
        "MCP_UnitDelete",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def unit_find_assets(query: Any) -> Dict[str, Any]:
    """Find project assets useful for MassBattle unit authoring."""
    return await get_connection().send_command("MCP_UnitFindAssets", {"QueryJson": _json_arg(query)})


@mcp.tool()
async def projectile_get_api_status() -> Dict[str, Any]:
    """List projectile DataAsset CRUD, schema, and validation capabilities."""
    return await get_connection().send_command("MCP_ProjectileGetApiStatus")


@mcp.tool()
async def projectile_list(options: Any = None) -> Dict[str, Any]:
    """List MassBattle projectile configuration DataAssets."""
    return await get_connection().send_command(
        "MCP_ProjectileList",
        {"OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_query(query: Any = None) -> Dict[str, Any]:
    """Query MassBattle projectile configuration DataAssets by path or name."""
    return await get_connection().send_command(
        "MCP_ProjectileQuery",
        {"QueryJson": _json_arg(query)},
    )


@mcp.tool()
async def projectile_get(projectile_path: str, options: Any = None) -> Dict[str, Any]:
    """Read one projectile DataAsset in active-only or full source-aligned form."""
    return await get_connection().send_command(
        "MCP_ProjectileGet",
        {"ProjectilePath": projectile_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_get_schema(options: Any = None) -> Dict[str, Any]:
    """Read projectile field types, enums, conditions, tooltips, and write rules."""
    return await get_connection().send_command(
        "MCP_ProjectileGetSchema",
        {"OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_create(create_spec: Any, save_assets: bool = True) -> Dict[str, Any]:
    """Create a projectile DataAsset from a template or class defaults."""
    return await get_connection().send_command(
        "MCP_ProjectileCreate",
        {"CreateSpecJson": _json_arg(create_spec), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def projectile_write(
    projectile_path: str,
    patch: Any,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Union-write source-aligned projectile data after transient preflight and validation."""
    return await get_connection().send_command(
        "MCP_ProjectileWrite",
        {
            "ProjectilePath": projectile_path,
            "PatchJson": _json_arg(patch),
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def projectile_validate(projectile_path: str, options: Any = None) -> Dict[str, Any]:
    """Validate movement, damage ownership, triggers, lifecycle FX, and duplicate explosions."""
    return await get_connection().send_command(
        "MCP_ProjectileValidate",
        {"ProjectilePath": projectile_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def projectile_delete(projectile_path: str, options: Any = None) -> Dict[str, Any]:
    """Plan or delete a projectile DataAsset; dry_run=true by default."""
    return await get_connection().send_command(
        "MCP_ProjectileDelete",
        {"ProjectilePath": projectile_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def style_summarize_units(options: Any = None) -> Dict[str, Any]:
    """Summarize MassBattle unit organization by style, family, and path category."""
    return await get_connection().send_command("MCP_StyleSummarizeUnits", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def style_plan_organize_units(options: Any = None) -> Dict[str, Any]:
    """Plan style-based MassBattle unit folder organization without moving assets."""
    return await get_connection().send_command("MCP_StylePlanOrganizeUnits", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def editor_get_status() -> Dict[str, Any]:
    """List MassBattle unit editor workflow capabilities."""
    return await get_connection().send_command("MCP_EditorGetStatus")


@mcp.tool()
async def editor_list_profiles(options: Any = None) -> Dict[str, Any]:
    """List MassBattle unit style profiles and authoring recipes."""
    return await get_connection().send_command("MCP_EditorListProfiles", {"OptionsJson": _json_arg(options)})


@mcp.tool()
async def editor_get_profile(profile_type: str, profile_id: str) -> Dict[str, Any]:
    """Read one MassBattle unit style profile or recipe."""
    return await get_connection().send_command(
        "MCP_EditorGetProfile",
        {"ProfileType": profile_type, "ProfileId": profile_id},
    )


@mcp.tool()
async def editor_plan_create_vat_unit(spec: Any) -> Dict[str, Any]:
    """Diagnostic: preview the MassBattleTools DoAll-equivalent VAT unit plan; strict apply still requires complete canonical inputs."""
    return await get_connection().send_command("MCP_EditorPlanCreateVatUnit", {"SpecJson": _json_arg(spec)})


@mcp.tool()
async def editor_validate_create_vat_unit(spec: Any) -> Dict[str, Any]:
    """Diagnostic: validate DoAll-equivalent VAT unit inputs without writing assets."""
    return await get_connection().send_command("MCP_EditorValidateCreateVatUnit", {"SpecJson": _json_arg(spec)})


@mcp.tool()
async def editor_apply_create_vat_unit(
    spec: Any,
    save_assets: bool = True,
    compact_response: bool = True,
) -> Dict[str, Any]:
    """Primary non-selection DoAll-equivalent VAT unit authoring entry; requires canonical complete inputs and validates before writing assets."""
    return await get_connection().send_command(
        "MCP_EditorApplyCreateVatUnit",
        {"SpecJson": _json_arg_with_defaults(spec, {"compact_response": compact_response}), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def unit_plan_write(unit_path: str, unit_data: Any) -> Dict[str, Any]:
    """Plan a union-write and return its diff without mutating the unit."""
    return await get_connection().send_command(
        "MCP_UnitPlanMergeUpdate",
        {"UnitPath": unit_path, "UnitDataJson": _json_arg(unit_data)},
    )


@mcp.tool()
async def unit_preview_plan(plan_id: str) -> Dict[str, Any]:
    """Read a previously created unit mutation plan and its complete diff."""
    return await get_connection().send_command(
        "MCP_UnitPreviewDiff",
        {"PlanId": plan_id},
    )


@mcp.tool()
async def unit_apply_plan(plan_id: str, save_assets: bool = True) -> Dict[str, Any]:
    """Apply a reviewed unit mutation plan and optionally save the asset."""
    return await get_connection().send_command(
        "MCP_UnitApplyPlan",
        {"PlanId": plan_id, "bSaveAssets": save_assets},
    )


@mcp.tool()
async def editor_plan_create_vat_unit_from_selection(options: Any = None) -> Dict[str, Any]:
    """Diagnostic: infer the DoAll spec from current editor selection or selected_assets and return it for review."""
    return await get_connection().send_command(
        "MCP_EditorPlanCreateVatUnitFromSelection",
        {"OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def editor_apply_create_vat_unit_from_selection(
    options: Any = None,
    save_assets: bool = True,
    compact_response: bool = True,
) -> Dict[str, Any]:
    """Primary one-click current selection -> generate entry matching the MassBattleTools DoAll workflow."""
    return await get_connection().send_command(
        "MCP_EditorApplyCreateVatUnitFromSelection",
        {"OptionsJson": _json_arg_with_defaults(options, {"compact_response": compact_response}), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def editor_inspect_actor_assembly(actor_path: str, options: Any = None) -> Dict[str, Any]:
    """Inspect an Actor's modular skeletal/static meshes, effective materials, and resolved weapon bind bones without writing assets."""
    return await get_connection().send_command(
        "MCP_EditorInspectActorAssembly",
        {"ActorPath": actor_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def editor_inspect_vat_animation(spec: Any) -> Dict[str, Any]:
    """Audit assembled skin weights, VAT position-frame motion, lookup UVs, and the baked soldier animation profile."""
    return await get_connection().send_command(
        "MCP_EditorInspectVatAnimation",
        {"SpecJson": _json_arg(spec)},
    )


@mcp.tool()
async def editor_plan_create_vat_unit_from_actor(spec: Any) -> Dict[str, Any]:
    """Plan Actor component assembly followed by strict VAT unit authoring without writing assets."""
    return await get_connection().send_command(
        "MCP_EditorPlanCreateVatUnitFromActor",
        {"SpecJson": _json_arg(spec)},
    )


@mcp.tool()
async def editor_apply_create_vat_unit_from_actor(
    spec: Any,
    save_assets: bool = True,
    compact_response: bool = True,
) -> Dict[str, Any]:
    """Assemble an Actor and configured weapon into an animation-compatible SkeletalMesh, then author its strict VAT unit."""
    return await get_connection().send_command(
        "MCP_EditorApplyCreateVatUnitFromActor",
        {"SpecJson": _json_arg_with_defaults(spec, {"compact_response": compact_response}), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def editor_plan_organize_unit_assets(unit_path: str, options: Any = None) -> Dict[str, Any]:
    """Plan moving a MassBattle unit and linked generated/source assets into the selected style layout."""
    return await get_connection().send_command(
        "MCP_EditorPlanOrganizeUnitAssets",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def editor_apply_organize_unit_assets(
    unit_path: str,
    options: Any = None,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Apply a reviewed MassBattle unit organization plan; options default to dry_run=true."""
    return await get_connection().send_command(
        "MCP_EditorApplyOrganizeUnitAssets",
        {"UnitPath": unit_path, "OptionsJson": _json_arg(options), "bSaveAssets": save_assets},
    )


@mcp.tool()
async def effect_asset_get_api_status() -> Dict[str, Any]:
    """List generic MassBattle effect asset API capabilities."""
    return await get_connection().send_command("MCP_EffectAssetGetApiStatus")


@mcp.tool()
async def effect_asset_query(query: Any) -> Dict[str, Any]:
    """Query Niagara, Cascade, material, Blueprint, and related visual effect assets."""
    return await get_connection().send_command("MCP_EffectAssetQuery", {"QueryJson": _json_arg(query)})


@mcp.tool()
async def effect_asset_read_summary(asset_path: str, options: Any = None) -> Dict[str, Any]:
    """Read a typed summary for an effect-related asset."""
    return await get_connection().send_command(
        "MCP_EffectAssetReadSummary",
        {"AssetPath": asset_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def effect_asset_export_text(asset_path: str, options: Any = None) -> Dict[str, Any]:
    """Export deterministic text for an effect-related asset."""
    return await get_connection().send_command(
        "MCP_EffectAssetExportText",
        {"AssetPath": asset_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def effect_asset_soft_delete(asset_path: str, options: Any = None) -> Dict[str, Any]:
    """Move an unreferenced generic asset to trash; dry_run=true by default."""
    return await get_connection().send_command(
        "MCP_EffectAssetSoftDelete",
        {"AssetPath": asset_path, "OptionsJson": _json_arg(options)},
    )


@mcp.tool()
async def effect_duplicate_asset(source_asset_path: str, new_asset_name: str, package_path: str, save_assets: bool = True) -> Dict[str, Any]:
    """Duplicate an effect-related asset additively."""
    return await get_connection().send_command(
        "MCP_EffectDuplicateAsset",
        {
            "SourceAssetPath": source_asset_path,
            "NewAssetName": new_asset_name,
            "PackagePath": package_path,
            "bSaveAssets": save_assets,
        },
    )


@mcp.tool()
async def batch_fx_get_api_status() -> Dict[str, Any]:
    """List live Batch FX commands and their schemas, missing command IDs and Niagara graph limits."""
    return await get_connection().send_command("MCP_BatchFxGetApiStatus")


@mcp.tool()
async def batch_fx_inspect(system: str, request_id: str = "", purpose: str = "") -> Dict[str, Any]:
    """Read the full Batch FX compatibility matrix. Specify purpose to check one use, e.g.
    meshAttachments for the finished system or colliderBakeTemplate for a source template.
    Check batch_fx_get_api_status for the live purpose schema. Omit it on older editors.
    """
    args = {"system": system}
    if purpose:
        args["purpose"] = purpose
    return await command_invoke("BatchFX.Inspect", args, request_id=request_id)


@mcp.tool()
async def batch_fx_read_renderer_defaults(target_class_path: str, request_id: str = "") -> Dict[str, Any]:
    """Read Batch FX renderer Blueprint defaults by package, object or generated class path.
    Use data.classPath for RendererClass. Subtype is a tag. Returns the system, NDC, batch size,
    pooling cooldown and mesh attachment capability.
    """
    return await command_invoke("BatchFX.ReadRenderer", {"renderer": target_class_path}, request_id=request_id)


async def _batch_fx_write(command_id, args, dry_run, confirm, presentation, request_id):
    if type(dry_run) is not bool or confirm not in ("reject", "auto"):
        return {"success": False, "code": "InvalidArgs", "error": "Use a boolean dry_run and confirm=auto or reject."}
    flags = {"dryRun": dry_run, "confirm": confirm}
    if presentation is not None:
        flags["presentation"] = presentation
    return await command_invoke(command_id, {k: v for k, v in args.items() if v is not None}, flags, request_id)


@mcp.tool()
async def batch_fx_set_renderer_defaults(
    target_class_path: str,
    niagara_system_path: Optional[str] = None,
    ndc_burst_fx_path: Optional[str] = None,
    subtype: Optional[int] = None,
    render_batch_size: Optional[int] = None,
    pooling_cooldown: Optional[float] = None,
    save_assets: bool = True,
    mesh_attachments: Optional[bool] = None,
    dry_run: bool = True,
    confirm: Literal["auto", "reject"] = "auto",
    presentation: Optional[Literal["silent", "normal", "show"]] = None,
    request_id: str = "",
) -> Dict[str, Any]:
    """Preview a Batch FX renderer Blueprint update. Omitted properties keep their existing values.
    Apply with dry_run=false after review. save_assets=false applies in memory only. RendererClass
    selects the renderer. Subtype is a tag. Inspect the returned data.saved and read defaults back.
    """
    settings = {"system": niagara_system_path, "ndc": ndc_burst_fx_path, "subtype": subtype,
                "batchSize": render_batch_size, "poolingCooldown": pooling_cooldown,
                "meshAttachments": mesh_attachments}
    if type(save_assets) is not bool or all(value is None for value in settings.values()):
        return {"success": False, "code": "InvalidArgs",
                "error": "Specify a renderer setting and a boolean save_assets policy."}
    return await _batch_fx_write(
        "BatchFX.ConfigureRenderer", {"renderer": target_class_path, **settings, "save": save_assets},
        dry_run, confirm, presentation, request_id,
    )


@mcp.tool()
async def batch_fx_bake_mesh(
    output: str,
    mesh: str,
    material: Optional[str] = None,
    template: Optional[str] = None,
    dry_run: bool = True,
    confirm: Literal["auto", "reject"] = "auto",
    presentation: Optional[Literal["silent", "normal", "show"]] = None,
    request_id: str = "",
) -> Dict[str, Any]:
    """Preview baking a new Batch FX Niagara GPU mesh system for User.ColliderPose attachments.
    Provide a new /Game/ output package and a static mesh. Optional material overrides all sections.
    Omit template to use the registered attached GPU template. dry_run=false compiles and saves the
    new asset. Existing packages are never overwritten. Inspect the output with batch_fx_inspect.
    """
    return await _batch_fx_write(
        "ColliderFX.Bake", {"output": output, "mesh": mesh, "material": material, "template": template},
        dry_run, confirm, presentation, request_id,
    )


@_unavailable_on_legacy_engine()
async def niagara_get_api_status() -> Dict[str, Any]:
    """List Niagara MCP API capabilities."""
    return await get_connection().send_command("MCP_NiagaraGetApiStatus")


@_unavailable_on_legacy_engine()
async def niagara_query(query: Any) -> Dict[str, Any]:
    """Query Niagara systems by path or name text."""
    return await get_connection().send_command("MCP_NiagaraQuery", {"QueryJson": _json_arg(query)})


@_unavailable_on_legacy_engine()
async def niagara_read_summary(system_path: str, options: Any = None) -> Dict[str, Any]:
    """Read a Niagara system summary."""
    return await get_connection().send_command(
        "MCP_NiagaraReadSummary",
        {"SystemPath": system_path, "OptionsJson": _json_arg(options)},
    )


@_unavailable_on_legacy_engine()
async def niagara_read_module(system_path: str, selector: Any) -> Dict[str, Any]:
    """Read one Niagara module node and pins."""
    return await get_connection().send_command(
        "MCP_NiagaraReadModule",
        {"SystemPath": system_path, "SelectorJson": _json_arg(selector)},
    )


@mcp.tool()
async def effect_discard_unsaved_duplicate(asset_path: str) -> Dict[str, Any]:
    """Discard only an unsaved in-memory duplicate created by this MCP editor session."""
    return await get_connection().send_command(
        "MCP_EffectDiscardUnsavedDuplicate",
        {"AssetPath": asset_path},
    )


@_unavailable_on_legacy_engine()
async def niagara_read_graph(system_path: str, selector: Any = None) -> Dict[str, Any]:
    """Read Niagara script graphs with stable node/pin ids and explicit links."""
    return await get_connection().send_command(
        "MCP_NiagaraReadGraph",
        {"SystemPath": system_path, "SelectorJson": _json_arg(selector)},
    )


@_unavailable_on_legacy_engine()
async def niagara_compare_systems(
    source_system_path: str,
    target_system_path: str,
    options: Any = None,
) -> Dict[str, Any]:
    """Compare a source Niagara system with a duplicate/translation using source-neutral fingerprints."""
    return await get_connection().send_command(
        "MCP_NiagaraCompareSystems",
        {
            "SourceSystemPath": source_system_path,
            "TargetSystemPath": target_system_path,
            "OptionsJson": _json_arg(options),
        },
    )


@_unavailable_on_legacy_engine()
async def niagara_read_all(system_path: str, options: Any = None) -> Dict[str, Any]:
    """Read reflected Niagara properties plus every function-call module and pin."""
    return await get_connection().send_command(
        "MCP_NiagaraReadAll",
        {"SystemPath": system_path, "OptionsJson": _json_arg(options)},
    )


@_unavailable_on_legacy_engine()
async def niagara_export_text(system_path: str, options: Any = None) -> Dict[str, Any]:
    """Export deterministic Niagara text for close reading."""
    return await get_connection().send_command(
        "MCP_NiagaraExportText",
        {"SystemPath": system_path, "OptionsJson": _json_arg(options)},
    )


@_unavailable_on_legacy_engine()
async def niagara_merge_write(system_path: str, patch: Any, save_assets: bool = False) -> Dict[str, Any]:
    """Union-merge Niagara property writes. This does not delete."""
    return await get_connection().send_command(
        "MCP_NiagaraMergeWrite",
        {"SystemPath": system_path, "PatchJson": _json_arg(patch), "bSaveAssets": save_assets},
    )


@_unavailable_on_legacy_engine()
async def niagara_set_module_pin(
    system_path: str,
    selector: Any,
    pin_name: str,
    value_text: str,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Set one Niagara function-call module input pin default value."""
    return await get_connection().send_command(
        "MCP_NiagaraSetModulePin",
        {
            "SystemPath": system_path,
            "SelectorJson": _json_arg(selector),
            "PinName": pin_name,
            "ValueText": value_text,
            "bSaveAssets": save_assets,
        },
    )


@_unavailable_on_legacy_engine()
async def niagara_apply_graph_edit(
    system_path: str,
    edit: Any,
    save_assets: bool = False,
) -> Dict[str, Any]:
    """Apply ordered Niagara graph edits, compile once, validate preservation, and optionally save."""
    return await get_connection().send_command(
        "MCP_NiagaraApplyGraphEdit",
        {"SystemPath": system_path, "EditJson": _json_arg(edit), "bSaveAssets": save_assets},
    )


@_unavailable_on_legacy_engine()
async def niagara_batch_translate(
    manifest: Any,
    apply: bool = False,
    save_assets: bool = True,
) -> Dict[str, Any]:
    """Preflight or execute an explicit source-first Niagara translation manifest; never guesses visual edits."""
    if isinstance(manifest, str):
        try:
            manifest = json.loads(manifest)
        except Exception as exc:
            return {"success": False, "error": f"Manifest is not valid JSON: {exc}"}
    if not isinstance(manifest, dict):
        return {"success": False, "error": "Manifest must be a JSON object."}

    schema = manifest.get("schema", "massbattle.niagara.translation_manifest.v1")
    if schema != "massbattle.niagara.translation_manifest.v1":
        return {"success": False, "error": f"Unsupported manifest schema: {schema}"}
    items = manifest.get("items")
    if not isinstance(items, list) or not items:
        return {"success": False, "error": "Manifest requires a non-empty items array."}
    if len(items) > 256:
        return {"success": False, "error": "Manifest items is limited to 256 entries."}

    stop_on_error = bool(manifest.get("stop_on_error", True))
    preflight: list[Dict[str, Any]] = []
    preflight_errors: list[Dict[str, Any]] = []
    seen_ids: set[str] = set()
    seen_targets: set[str] = set()

    for index, raw_item in enumerate(items):
        item_errors: list[str] = []
        if not isinstance(raw_item, dict):
            preflight_errors.append({"index": index, "errors": ["item must be an object"]})
            continue

        item_id = str(raw_item.get("id") or f"item_{index:03d}")
        source = raw_item.get("source_system_path")
        new_name = raw_item.get("new_asset_name")
        package_path = raw_item.get("package_path")
        edit = raw_item.get("edit", {"operations": []})
        comparison = raw_item.get("comparison", {})
        if isinstance(edit, str):
            try:
                edit = json.loads(edit)
            except Exception as exc:
                item_errors.append(f"edit is not valid JSON: {exc}")
        if isinstance(comparison, str):
            try:
                comparison = json.loads(comparison)
            except Exception as exc:
                item_errors.append(f"comparison is not valid JSON: {exc}")

        if item_id in seen_ids:
            item_errors.append(f"duplicate id: {item_id}")
        seen_ids.add(item_id)
        if not isinstance(source, str) or not source.strip():
            item_errors.append("source_system_path is required")
        if not isinstance(new_name, str) or not new_name.strip():
            item_errors.append("new_asset_name is required")
        if not isinstance(package_path, str) or not package_path.startswith("/Game/"):
            item_errors.append("package_path must start with /Game/")
        if not isinstance(edit, dict) or not isinstance(edit.get("operations"), list):
            item_errors.append("edit must be an object with an operations array")
        if not isinstance(comparison, dict):
            item_errors.append("comparison must be an object")

        target = ""
        if isinstance(new_name, str) and isinstance(package_path, str):
            package_path = package_path.rstrip("/")
            target = f"{package_path}/{new_name}.{new_name}"
            if target in seen_targets:
                item_errors.append(f"duplicate target: {target}")
            seen_targets.add(target)
            if source == target:
                item_errors.append("source and target must be different assets")

        source_read: Dict[str, Any] = {}
        target_read: Dict[str, Any] = {}
        if not item_errors:
            source_read = await get_connection().send_command(
                "MCP_NiagaraReadSummary",
                {"SystemPath": source, "OptionsJson": '{"include_modules":false}'},
            )
            if not source_read.get("success"):
                item_errors.append(f"source read failed: {source_read.get('error', source_read)}")
            else:
                target_read = await get_connection().send_command(
                    "MCP_NiagaraReadSummary",
                    {"SystemPath": target, "OptionsJson": '{"include_modules":false}'},
                )
                if target_read.get("success"):
                    item_errors.append(f"target already exists: {target}")

        record = {
            "index": index,
            "id": item_id,
            "source": source,
            "target": target,
            "edit": edit,
            "comparison": comparison,
            "source_ready_to_run": source_read.get("ready_to_run"),
            "errors": item_errors,
        }
        preflight.append(record)
        if item_errors:
            preflight_errors.append({"index": index, "id": item_id, "errors": item_errors})

    if preflight_errors or not apply:
        return {
            "success": not preflight_errors,
            "schema": schema,
            "apply_requested": apply,
            "mutated": False,
            "item_count": len(items),
            "preflight": preflight,
            "errors": preflight_errors,
        }

    results: list[Dict[str, Any]] = []

    async def discard_failed_duplicate(result: Dict[str, Any], target: str) -> None:
        cleanup = await get_connection().send_command(
            "MCP_EffectDiscardUnsavedDuplicate",
            {"AssetPath": target},
        )
        result["cleanup"] = cleanup

    for item in preflight:
        result: Dict[str, Any] = {
            "index": item["index"],
            "id": item["id"],
            "source": item["source"],
            "target": item["target"],
            "success": False,
            "saved": False,
        }
        duplicate = await get_connection().send_command(
            "MCP_EffectDuplicateAsset",
            {
                "SourceAssetPath": item["source"],
                "NewAssetName": item["target"].rsplit("/", 1)[-1].split(".", 1)[0],
                "PackagePath": item["target"].rsplit("/", 1)[0],
                "bSaveAssets": False,
            },
        )
        result["duplicate"] = duplicate
        if not duplicate.get("success"):
            result["error"] = f"duplicate failed: {duplicate.get('error', duplicate)}"
            results.append(result)
            if stop_on_error:
                break
            continue

        target = duplicate.get("asset_path", item["target"])
        clone_compare = await get_connection().send_command(
            "MCP_NiagaraCompareSystems",
            {
                "SourceSystemPath": item["source"],
                "TargetSystemPath": target,
                # Asset duplication is intentionally unsaved and may not have entered Niagara's
                # compile queue yet.  This gate proves source-neutral structural identity; the
                # following graph-edit barrier compiles and enforces ready-to-run before save.
                "OptionsJson": '{"mode":"exact","require_ready_to_run":false}',
            },
        )
        result["clone_comparison"] = clone_compare
        if not clone_compare.get("success"):
            result["error"] = "duplicate is not an exact source-neutral clone"
            await discard_failed_duplicate(result, target)
            results.append(result)
            if stop_on_error:
                break
            continue

        edit_result = await get_connection().send_command(
            "MCP_NiagaraApplyGraphEdit",
            {
                "SystemPath": target,
                "EditJson": _json_arg(item["edit"]),
                "bSaveAssets": False,
            },
        )
        result["edit"] = edit_result
        if not edit_result.get("success"):
            result["error"] = f"graph edit failed: {edit_result.get('error', edit_result)}"
            await discard_failed_duplicate(result, target)
            results.append(result)
            if stop_on_error:
                break
            continue

        comparison = dict(item["comparison"])
        comparison.setdefault("mode", "translation")
        comparison.setdefault("require_ready_to_run", True)
        translation_compare = await get_connection().send_command(
            "MCP_NiagaraCompareSystems",
            {
                "SourceSystemPath": item["source"],
                "TargetSystemPath": target,
                "OptionsJson": _json_arg(comparison),
            },
        )
        result["translation_comparison"] = translation_compare
        if not translation_compare.get("success"):
            result["error"] = "translation did not satisfy the declared source-preservation policy"
            await discard_failed_duplicate(result, target)
            results.append(result)
            if stop_on_error:
                break
            continue

        if save_assets:
            save_result = await get_connection().send_command(
                "MCP_NiagaraApplyGraphEdit",
                {
                    "SystemPath": target,
                    "EditJson": '{"operations":[],"validation":{"require_ready_to_run":true}}',
                    "bSaveAssets": True,
                },
            )
            result["save"] = save_result
            if not save_result.get("success") or not save_result.get("saved"):
                result["error"] = f"save validation failed: {save_result.get('error', save_result)}"
                await discard_failed_duplicate(result, target)
                results.append(result)
                if stop_on_error:
                    break
                continue
            result["saved"] = True

        result["success"] = True
        results.append(result)

    failed = [item for item in results if not item.get("success")]
    return {
        "success": not failed and len(results) == len(items),
        "schema": schema,
        "apply_requested": True,
        "mutated": bool(results),
        "save_requested": save_assets,
        "item_count": len(items),
        "processed_count": len(results),
        "failed_count": len(failed),
        "results": results,
    }


@_unavailable_on_legacy_engine()
async def niagara_set_emitter_enabled(system_path: str, emitter_name: str, enabled: bool, save_assets: bool = True) -> Dict[str, Any]:
    """Explicitly enable or disable one Niagara emitter handle."""
    return await get_connection().send_command(
        "MCP_NiagaraSetEmitterEnabled",
        {
            "SystemPath": system_path,
            "EmitterName": emitter_name,
            "bEnabled": enabled,
            "bSaveAssets": save_assets,
        },
    )


@_unavailable_on_legacy_engine()
async def niagara_delete(system_path: str, delete_spec: Any, save_assets: bool = False) -> Dict[str, Any]:
    """Run explicit Niagara delete operations such as renderer or user-parameter removal."""
    return await get_connection().send_command(
        "MCP_NiagaraDelete",
        {"SystemPath": system_path, "DeleteJson": _json_arg(delete_spec), "bSaveAssets": save_assets},
    )


@_unavailable_on_legacy_engine()
async def niagara_add_sprite_renderer(
    system_path: str,
    emitter_name: str,
    renderer: Any,
    save_assets: bool = False,
) -> Dict[str, Any]:
    """Add one configured sprite renderer to an existing Niagara emitter."""
    return await get_connection().send_command(
        "MCP_NiagaraAddSpriteRenderer",
        {
            "SystemPath": system_path,
            "EmitterName": emitter_name,
            "RendererJson": _json_arg(renderer),
            "bSaveAssets": save_assets,
        },
    )


if __name__ == "__main__":
    try:
        logger.info("Starting MassBattleEditorMCP server on stdio; Unreal bridge target %s:%s", UNREAL_HOST, UNREAL_PORT)
        mcp.run(transport="stdio")
    except Exception as exc:
        logger.exception("MassBattleEditorMCP server failed to start: %s", exc)
        print("MASSBATTLE_MCP_SERVER_START_FAILED")
