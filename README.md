# MassBattleEditorMCP

[中文文档](zh.md)

## Current Branch And Compatibility Policy

**The UE 5.6 branch supports Batch FX inspection, renderer Blueprint defaults and baking a new attached GPU mesh system.** Run `batch_fx_get_api_status()` against the editor to see the registered commands, their argument schemas and any missing operations.

The dedicated mesh bake uses a compatible template. Arbitrary Niagara graph editing and manifest translation are unavailable on this bridge. Check each connected editor's capabilities before using graph-specific examples.

At the project-plugin level, MassBattleEditorMCP depends only on [Mass Battle Frame](https://github.com/MassBattle/MassBattleFrame). All remaining native dependencies are shipped with Unreal Engine; the optional Python bridge requires Python 3.10 or newer and the `mcp` Python package. This repository is licensed under the [MIT License](LICENSE).

Batch effects are a real production requirement. If you use UE 5.6 or 5.7 and need source effects converted for MassBattle batch processing, you do not need to migrate the project or repeatedly work through the conversion with AI yourself. Send the source VFX assets, target Unreal Engine version, and effect requirements to the author via QQ `3440602831`; the author can customize and deliver the batch effects directly for your project. The customization fee only needs to be enough for the author to subscribe to ChatGPT Pro ×20.

Request template: `I use UE 5.6. These source VFX assets need to be converted into MassBattle batch effects: [assets and requirements]. Please customize and deliver the batch effects for this engine version.`

> Preview both writes first. Use `dry_run=false` only when the proposed destination and changes are approved.

I think RTS games are one of the best ways to reason about an AI society. Humans should not be trapped in every low-level action. Humans should define strategy, constraints, tradeoffs, and goals; AI and tools should turn those goals into executable tactical work. In the future, the scarce people will not be the ones who merely repeat implementation details. They will be the ones who can set direction, organize systems, judge outcomes, and take responsibility.

That is also why RTS matters to me. An ambitious RTS should not start with a vision of massive war, then cut the unit count down to a handful because the technology cannot carry the design. Scale is not decoration. Scale changes the gameplay, the tactical space, the presentation layer, and the tools required to build the game.

[Mass Battle Frame](https://github.com/MassBattle/MassBattleFrame) fits my taste because it aims at extreme performance. Only when the foundation is fast enough can we afford the things that look wasteful but create the experience: denser units, richer visuals, larger battlefields, and more tactical feedback. If your RTS target is thousands or tens of thousands of units, [Mass Battle Frame on Fab](https://www.fab.com/listings/191850b4-44d3-4455-aa76-874bc0196a10?lang=zh-cn) is not a luxury. It is necessary infrastructure.

When a plugin is good enough, hobbyists naturally start building around it. MassBattleEditorMCP is one proof of that. It is not a runtime feature of Mass Battle Frame. It is an editor tool hand that AI can use. It exposes unit, effect, material, renderer, Niagara, and DataAsset authoring as callable, readable, batchable editor operations, so AI can handle tactical asset translation while humans keep ownership of design judgment.

If your game already has thousands of units, this ecosystem is valuable. The story above may be dry, but it is real: strong core technology attracts surrounding community tools. Alongside this MCP plugin, there are other community plugins around Mass Battle and RTS workflows:

- [fogofwar](https://github.com/winyunq/FogOfWar): fog of war plugin, including the minimap plugin and scene fog plugin.
- [RTS InputSystem](https://github.com/winyunq/RTSInputSystem): RTS control system, including an RTS camera, a minimap-visible camera view that can work with the fogofwar minimap, and a unit selection panel.
- [landmark](https://github.com/winyunq/LandmarkSystem): scene editing system, including editor text at specific coordinates, building generation in specific areas, and spawning specified counts of Mass Battle Frame units at specific locations.

## Plugin Positioning: Editor Tools For Large-Scale Mass Battle Workflows

MassBattleEditorMCP turns tactical asset and configuration translation in Mass Battle workflows into callable, readable, batchable editor operations. It supports unit creation, configuration translation, batch-effect conversion, and presentation-chain translation across animation, materials, meshes, and FX.

Developers should not spend most of their time manually adapting one unit or effect at a time. This plugin lets them verify whether rules match strategic design goals faster.

## Core Capabilities

The default rhythm is read first, create or union-write next, explicitly delete only when needed, and read back after changes. The goal is repeatability and traceability.
You can use it to differentiate unit presentation and balance data, or to adapt non-batched assets into scalable batch-processing systems.

## Entry Points

Online documentation: `https://github.com/MassBattle/MassBattleEditorMCP`
Local documentation entry: `Document/index.html` (`Document` worktree / `Document` branch)

### Discover and preview a task

Restart the Python server and rebuild the UE plugin together. Keep the Python modules and `massbattle_aliases.json` beside the server. This bridge talks directly to the registered MassBattle commands, including on UE 5.6 without an additional engine MCP. Check the live manifest for the arguments available in your installation.

- Start with `command_search(query="bake cape and verify collision")`. Search accepts English, Chinese, command IDs and field paths. Inspect the first match, fill `missing` and check `command_describe`. Use `refresh=true` after restarting the editor.
- Preview `Creator.BakeComposite` with `template`, `clipSource` and `flags={"dryRun":true}`. For a prepared single mesh, preview `Creator.BakeStandard` with `attPath`, `assetName`, `generatePath` and optional `configPaths`, `modes`, `screenSizes`. Inspect the planned targets and unresolved outputs. Keep the same arguments and pass `revision` from the plan for an authorized write.
- After generation, check `data.assets` and use `Bake.Inspect` with `asset` set to the output AgentConfig or renderer. Request `requireCloth`, `requireRagdoll` or `requireQuery` as needed. Use `details=true` for clip rows and `crc=true` for texture hashes. `Bake.Validate` reports blocking failures. Pending compilation and unobserved runtime results need separate checks.
- To add an animation, read `MeshPrep.GetAnimSets` and preview `MeshPrep.PatchAnimSets` with `asset` and `edits=[{"op":"add","set":"Default","bucket":"other","clipPath":"/Game/Anim/Swing.Swing"}]`. Supply the actual set name. Omitted buckets remain intact.
- For bone hits, describe `Spatial.Query` and pass `bones=true`, `agent`, `boneShape` and `shape`. Check `Sim.BodyPoses` for the same agent and tick. For Blueprint pins, try `Blueprint.DescribeTraceNode` with `{"node":"TraceAgentBones","shape":"CapsuleSweep","target":"Agent"}`. Use `TraceEntity` for entity sweeps.
- Preview `MoveBench.Run` on TestMap_MoveBenchmark. After an authorized run, retain `runId` and poll `MoveBench.Status` until `terminal=true`, including after `MoveBench.Cancel`. Check `Debugger.GetState` → `data.recovery` for resync progress and hash verification. For `Debugger.Capture`, read with `action=status` and the capture `id`. Starting one requires `action=start`, an `agent` handle and authorization.
- `recipe_run(recipe_id="session.pause_step_resume")` previews a reviewed simulation sequence. Use `execute=true` and an explicit `world_path` only for an authorized run. A failed sequence retains completed effects.
- Give writes a unique `request_id`. On disconnect, use `operation_status(request_id)` to check the original call. A finished invocation can still have pending asynchronous work.

### Generic command bridge

The registry provides the following lower-level operations.

- `command_list(panel?, contains?)` — every registered command with its arguments.
- `command_describe(command_id)` — one command's full argument contract.
- `command_invoke(command_id, args?, flags?, request_id?, background?)` — by default run it and return `{success, ok, code, message,
  outputs, data}`. `flags` accepts `dryRun`, `confirm` and `presentation`.

For a long `Creator.BakeStandard` or `Creator.BakeComposite` call, use a fresh ID you can recover if the connection drops. For example, preview a composite bake with the following calls, substituting your actual package paths and a unique ID.

```python
command_invoke("Creator.BakeComposite", {"template": "/Game/Test/Assembly", "clipSource": "/Game/Test/ATT"},
               flags={"dryRun": True}, request_id="cape-plan-17", background=True)
operation_status("cape-plan-17")
```

`Pending` confirms queueing only. The game thread can stay busy, so poll only `operation_status` while waiting. It reports the latest `stage`, UTC `updatedAt` and up to 128 observed `savedPackages` (`savedPackagesTruncated` indicates more). On `Finished`, inspect `result.success`, `result.data.plan` or `result.data.assets` even for partial failures. The editor retains 64 receipts in memory. A duplicate ID is rejected while retained. A disconnect does not cancel work. If the outcome is unknown or the result was omitted, inspect the target assets and do not resubmit an uncertain write.

`presentation` decides what the editor shows while the command runs, independently of `confirm`:
`silent` suppresses dialogs, progress windows, tab/selection/focus changes and notifications (the
command still runs and may block the game thread); `show` keeps the normal UI and then opens the
affected panel, applies the outputs as its scope, syncs the Content Browser and shows a result
notification; `normal` is the editor's own behaviour and the default. A command whose model lives
in a panel refuses `silent` with `NeedsPanel` while that panel is closed. Set
`MASSBATTLE_MCP_PRESENTATION=silent|normal|show` to give the whole server a default; a per-call
flag wins.

This is how the runtime command families (`Sim.*`, `Spatial.Query`, `Spawn.Batch`, `Damage.Apply`,
`Debuff.List`, `Anim.*`, `Recipes.*`) and the config families (`Config.*`) reach an agent without a
second hand-written API. The manifest is generated from the registry, so a new command appears here
the moment it is registered. Contract: `Docs/Design/SimCommandSurface.md` and
`Docs/Design/ConfigCommandSurface.md` in the MassBattle plugin.

## AI Skills

This repository includes Codex skills under `skills/`:

- `skills/massbattle-effect-mcp` covers Batch FX compatibility checks, mesh baking, renderer setup and local mesh attachments.
- `skills/massbattle-instant-damage-fx` covers agent-resolved attacks and one-shot Burst FX.
- `skills/massbattle-projectile-authoring` covers projectile-owned travel, collision, damage, lifecycle and flight FX.
- `skills/massbattle-unit-authoring`: creates and edits MassBattle units from selected assets, SkeletalMeshes, or Actor Blueprint assemblies with socket-bound weapons, then links validated direct-attack or projectile configurations into unit arrays.

There is only one meaning of Niagara batch conversion in these skills:

`BatchE([C0, C1, ..., Cn]) == [E(C0), E(C1), ..., E(Cn)]`

The source effect's visual graph remains the effect. The conversion replaces per-unit spawn/transform scheduling with MassBattleFrame Burst NDC or Attached array input. GPU simulation, pooling, template duplication, renderer CDO edits, or setting `SubType` alone are not batch conversion. Instant versus projectile is a gameplay-ownership decision; both routes use this same Niagara conversion contract.

Install to local Codex:

```powershell
Copy-Item -Recurse -Force .\skills\massbattle-unit-authoring $env:USERPROFILE\.codex\skills\
Copy-Item -Recurse -Force .\skills\massbattle-effect-mcp $env:USERPROFILE\.codex\skills\
Copy-Item -Recurse -Force .\skills\massbattle-instant-damage-fx $env:USERPROFILE\.codex\skills\
Copy-Item -Recurse -Force .\skills\massbattle-projectile-authoring $env:USERPROFILE\.codex\skills\
```

If `CODEX_HOME` is set, copy them to `$env:CODEX_HOME\skills\`.
MCP is the editor tool interface. For unit authoring, the default AI-facing path mirrors the official `/MassBattle/Core/MassBattleTools` DoAll button: one apply call creates or refreshes the mesh, materials, VAT textures, renderer, and unit config while returning warnings for inferred fields. Plan/validate tools remain available as diagnostics, but they are not the normal creation workflow.

### Codex MCP Server Installation

MassBattleEditorMCP has two Codex-facing layers:

1. A local TCP bridge inside the UE editor plugin, listening on `127.0.0.1:55258` by default.
2. `Resources/Python/MassBattleMcpServer.py`, a STDIO MCP server that forwards Codex tool calls to the UE bridge.

Install to Codex:

```powershell
.\Scripts\Install-CodexMassBattleMCP.ps1
```

Quickly check the installation and UE bridge:

```powershell
.\Scripts\QuickStart-CodexMassBattleMCP.ps1
```

After installation, restart Codex or start a new session. The UE editor must also load this plugin before the bridge starts listening.
After successful installation, you should see `massbattle-editor-mcp` and be able to call primitive tools such as `unit_get`, `unit_create`, `projectile_get`, `projectile_write`, `projectile_validate`, `editor_apply_create_vat_unit_from_selection`, and `effect_asset_read_summary`.

Note: `FFxConfig.AgentBehaviorState` uses `EAgentBehaviorState`. Writable values include `None`, `Appearing`, `Sleeping`, `Patrolling`, `Attacking`, `Hit`, and `Dying`. Hit FX should use `Hit`; do not write the runtime flag name `BeingHit` into this field.

## MCP Capability List

| Category | MCP Tool | Status | Purpose |
| --- | --- | :---: | --- |
| Connection / diagnostics | `massbattle_ping` | Available | Confirm that the Codex MCP server can connect to the UE editor bridge. |
| Connection / diagnostics | `unit_get_api_status` | Available | Read Unit MCP capabilities. |
| Connection / diagnostics | `effect_asset_get_api_status` | Available | Read generic Effect Asset MCP capabilities. |
| Connection / diagnostics | `batch_fx_get_api_status` | Available | List live Batch FX command schemas, missing IDs and graph limitations. |
| Connection / diagnostics | `projectile_get_api_status` | Available | Read Projectile DataAsset CRUD, schema, and validation capabilities. |
| Unit MCP | `unit_list` | Available | List `MassBattleAgentConfigDataAsset` unit config assets. |
| Unit MCP | `unit_get` | Available | Read one unit config with simple/full views and default filtering. |
| Unit MCP | `unit_get_schema` | Available | Read editable unit fields, types, roles, and tooltips. |
| Unit MCP | `unit_export` | Available | Export compact unit balance tables for analysis or batch review. |
| Unit MCP | `unit_find_assets` | Available | Find candidate SkeletalMesh, Renderer, Niagara, and related assets for unit authoring. |
| Unit MCP | `unit_create` | Available | Create a new unit; use the default template when no template is provided; optional initial unit data is supported. |
| Unit MCP | `unit_plan_write` | Available | Plan a union-write and return a reviewable diff without mutating the unit. |
| Unit MCP | `unit_preview_plan` | Available | Read a saved unit mutation plan and its complete diff. |
| Unit MCP | `unit_apply_plan` | Available | Apply a reviewed unit mutation plan and optionally save the unit. |
| Unit MCP | `unit_write` | Available | Union-write partial source-aligned JSON to an existing unit; omitted fields stay unchanged. |
| Unit MCP | `unit_delete` | Available | Explicitly delete or soft-delete a unit; dry-run by default. |
| Projectile MCP | `projectile_list` | Available | List `MassBattleProjectileConfigDataAsset` assets under selected roots. |
| Projectile MCP | `projectile_query` | Available | Query projectile configs by path or name. |
| Projectile MCP | `projectile_get` | Available | Read one projectile in active-only or complete source-aligned form. |
| Projectile MCP | `projectile_get_schema` | Available | Read projectile fields, enum values, edit conditions, and write rules. |
| Projectile MCP | `projectile_create` | Available | Create a projectile from class defaults or an existing template after transient validation. |
| Projectile MCP | `projectile_write` | Available | Union-write a partial projectile patch; array append/replace must be explicit and validation runs before mutation. |
| Projectile MCP | `projectile_validate` | Available | Validate movement, damage ownership, triggers, lifecycle FX, linked units, and duplicate explosions. |
| Projectile MCP | `projectile_delete` | Available | Plan or execute guarded soft/hard deletion; dry-run by default. |
| Style MCP | `style_summarize_units` | Available | Summarize unit assets by style, family, and path category. |
| Style MCP | `style_plan_organize_units` | Available | Plan style-based unit folder organization without moving assets. |
| Unit Editor MCP | `editor_get_status` | Available | Read unit editor workflow capabilities. |
| Unit Editor MCP | `editor_list_profiles` | Available | List style profiles and authoring recipes. |
| Unit Editor MCP | `editor_get_profile` | Available | Read one profile or recipe. |
| Unit Editor MCP | `editor_plan_create_vat_unit` | Diagnostic | Preview the DoAll-equivalent VAT unit plan; strict apply still requires complete canonical inputs. |
| Unit Editor MCP | `editor_apply_create_vat_unit` | Available | Primary non-selection DoAll-equivalent generation entry; validates complete canonical inputs before mesh conversion, VAT material creation, VAT bake, renderer duplication, and unit config writes. |
| Unit Editor MCP | `editor_plan_create_vat_unit_from_selection` | Diagnostic | Infer a DoAll spec from current editor selection or `selected_assets`, then return a reviewable plan. |
| Unit Editor MCP | `editor_apply_create_vat_unit_from_selection` | Available | Primary one-click "current selection -> generate" entry point for AI-driven unit creation. |
| Unit Editor MCP | `editor_inspect_actor_assembly` | Available | Inspect an Actor's modular skeletal/static components, effective materials, socket transforms, and resolved weapon bind bones without writing assets. |
| Unit Editor MCP | `editor_inspect_vat_animation` | Available | Audit skin weights, baked vertex/bone motion, VAT lookup UVs, material switches/textures/scalars, and the canonical soldier animation profile. |
| Unit Editor MCP | `editor_plan_create_vat_unit_from_actor` | Diagnostic | Validate an Actor component/weapon override recipe and preview its persistent assembled SkeletalMesh plus strict VAT unit plan. |
| Unit Editor MCP | `editor_apply_create_vat_unit_from_actor` | Available | Assemble an Actor and rigidly bound static weapon into an animation-compatible persistent SkeletalMesh, then run the strict DoAll-equivalent VAT workflow. |
| Unit Editor MCP | `editor_plan_organize_unit_assets` | Available | Plan moving one unit and linked generated assets into the style layout. |
| Unit Editor MCP | `editor_apply_organize_unit_assets` | Available | Apply a reviewed unit asset organization plan; dry-run by default. |
| Effect Asset MCP | `effect_asset_query` | Available | Query visual assets such as Niagara, Cascade, Blueprint, Material, Texture, and Sound by `query/root/classes/limit`. |
| Effect Asset MCP | `effect_asset_read_summary` | Available | Read summaries for unknown effect asset types; returns dependency, referencer, and missing project dependency details. |
| Effect Asset MCP | `effect_asset_export_text` | Available | Export deterministic text for close AI reading and review. |
| Effect Asset MCP | `effect_asset_soft_delete` | Available | Plan a move of unreferenced assets to `_Trash`; live moves are blocked unless explicitly forced. |
| Effect Asset MCP | `effect_duplicate_asset` | Available | Additively duplicate assets without deleting or overwriting the source. |
| Effect Asset MCP | `effect_discard_unsaved_duplicate` | Available | Roll back only a duplicate created unsaved by this MCP session; any package already persisted to disk is rejected. |
| Batch FX MCP | `batch_fx_inspect` | Read | Inspect a Niagara system. For a single use, pass `purpose="colliderBakeTemplate"` on a source or `purpose="meshAttachments"` on an output. Use `data.status` (`Pending`, `Blocked`, `Ready`), `data.blockers` and `data.nextStep` for that purpose. Recheck after compilation. If the live schema lacks `purpose`, read the corresponding `data.compatibility` field. |
| Batch FX MCP | `batch_fx_read_renderer_defaults` | Read | Resolve an `AMassBattleFxRenderer` Blueprint or generated class and read its defaults. |
| Batch FX MCP | `batch_fx_set_renderer_defaults` | Preview by default | Update only supplied renderer fields. Use `save_assets=false` for in-memory edits. |
| Batch FX MCP | `batch_fx_bake_mesh` | Preview by default | Compile and save a new mesh system in an unused `/Game/` package. |

For a new mesh system, inspect `/MassBattle/Core/Templates/NS_FxRendererTemplate` and check `data.compatibility.colliderBakeTemplate`. Preview `batch_fx_bake_mesh(output="/Game/FX/NS_Marker", mesh="/Game/FX/SM_Marker")` with optional `material` and `template`. After an authorized apply, inspect the output for `meshAttachments`. Set the renderer Blueprint's `niagara_system_path` and `mesh_attachments=true`. Check `data.saved`, then read the defaults back. The generic command IDs are `BatchFX.Inspect`, `BatchFX.ReadRenderer`, `BatchFX.ConfigureRenderer` and `ColliderFX.Bake`. For raw commands explicitly pass `flags={"dryRun":true}` to preview.

The generated `data.classPath` selects `RendererClass`. The runtime can create and share a renderer by class. `SubType` is a tag. On terminal Agent contact, `ProjectileSpawn.OnHitMesh.Source` can use `Inline` from Visualize or `AttachedFx` from a single matching local attached OnBirth FX with `bLockstepNetworked=false`. See the [effect skill](skills/massbattle-effect-mcp/SKILL.md) for details. A template bake cannot establish source-faithful translation of an arbitrary Niagara graph.

Direct attacks and projectiles must not both own the same damage. A normal projectile-owned attack disables the agent's hit-time damage and lets the projectile DataAsset own travel, collision, damage, and lifecycle. Validation also rejects identical enabled `OnHit.SpawnFx` and `OnRemoval.SpawnFx` arrays, because both callbacks can run in one simulation tick and otherwise emit the same explosion twice.

The Python transport allows 5 seconds to connect and 630 seconds for a reply. The editor's default game-thread timeout is 600 seconds. A queued task may finish later. Use a fresh `request_id` for each call. Check `operation_status` and read back the target to establish the outcome. Do not resubmit an uncertain write.

### Actor-to-Unit VAT Authoring

`editor_apply_create_vat_unit_from_actor` is the public one-call entry point for turning an Actor Blueprint into a complete MassBattle unit. It accepts `actor_class` plus optional per-component overrides. The source Actor class and `MassBattleFrame` assets are read-only inputs and are never modified.

The implementation path is:

1. [`Resources/Python/MassBattleMcpServer.py`](Resources/Python/MassBattleMcpServer.py) exposes `editor_apply_create_vat_unit_from_actor` to MCP clients.
2. [`MassBattleMCPBridge.cpp`](Source/MassBattleEditorMCP/Private/MassBattleMCPBridge.cpp) or [`MassBattleEditorMCPCommandlet.cpp`](Source/MassBattleEditorMCP/Private/MassBattleEditorMCPCommandlet.cpp) dispatches the request inside Unreal Editor.
3. [`MassBattleActorUnitEditorMCPApi.cpp`](Source/MassBattleEditorMCP/Private/MassBattleActorUnitEditorMCPApi.cpp) spawns and inspects the Blueprint, applies component overrides, assembles a persistent SkeletalMesh, and resolves Actor-authoring defaults.
4. [`MassBattleUnitEditorMCPApi.cpp`](Source/MassBattleEditorMCP/Private/MassBattleUnitEditorMCPApi.cpp) runs the strict unit workflow that creates or refreshes the StaticMesh, material instances, VAT data and textures, renderer Blueprint, and AgentConfig.

VAT unit creation first uses discovered original textures. If filename-based discovery misses a source material texture, the editor MCP can inherit common texture parameters and used textures from the source skeletal material before creating the VAT material instance. Treat `defaulted_original_textures_from_source_material` warnings as review items and verify the generated material dependencies.

Modular SkeletalMesh components are merged through a persistent editor `MeshDescription`. Visible StaticMesh attachments such as weapons are copied into the root skeleton's **reference-pose model space** and rigidly weighted to the bone resolved from their socket. The attachment transform is `ComponentRelative * SocketLocal * ReferenceBoneToRoot`. Do not bake an evaluated animation-pose socket transform into source vertices, because skeletal skinning applies that bone animation later. `editor_inspect_actor_assembly` exposes `relative_to_root` for the spawned pose and `reference_pose_relative_to_root` for assembly. Source material slots remain canonical, and their texture expressions and package dependencies populate the generated VAT material inputs.

When Actor-driven authoring omits `animations`, it selects the 10 canonical `/Game/Unit/Action/Solider` sequences by default: Idle, Move, Appear, Attack, Hit, and Death A-E. It also defaults to configurable 30 Hz BoneMode with four bone influences and animation blend level 2. Source animation keys are resampled to the configured VAT rate before the official AnimToTexture bake, so projects such as Winyunq can explicitly select 24 Hz without changing the plugin default. Generated material instances persist both global and VAT-layer static overrides (`UseVAT`, `BoneMode`, the selected UV channel, influence count, and blend switches) so commandlet authoring cannot lose the animation permutation.

Strict non-selection VAT create requires canonical complete inputs: `skeletal_mesh`, `unit_name`, `target_package_path`, `parent_material`, `source_renderer_class`, `niagara_system`, `vat_sample_rate`, and `animations`. The Actor-driven wrapper resolves its documented animation, sample-rate, and LOD defaults before entering that strict workflow. Existing-unit refresh uses `target_unit`; new-unit creation also requires `template_unit`, `target_unit_package_path`, and `subtype`. Existing generated StaticMeshes block the run unless `overwrite_existing=true` is supplied, so refreshes cannot silently reuse stale mesh/material assets.

MassBattleTools DoAll correspondence for VAT units:

1. `FillTex`, `FillLod`, and `FillAnim` resolve textures, LOD settings, and animation arrays.
2. `CreateStaticMeshAndMat` converts the skeletal mesh and creates VAT material instances.
3. `CreateVATTextures` creates or updates the AnimToTexture DataAsset, bakes VAT textures, writes AnimDataTex, and updates material instances.
4. `CreateDataAsset` writes `Visualize`, `LODShared`, `AnimShared`, and runtime sample-rate defaults to the unit config.
5. `CreateRenderer` duplicates or updates the renderer Blueprint defaults.

The apply call runs validation before writing assets. The plan and validate calls expose these steps for review, but a normal AI command should still provide the complete spec up front.

## Niagara graph editing reference

Only use this section if the connected service advertises the listed graph operations. They are unavailable on this UE 5.6 bridge.

Use `niagara_read_graph` before any graph mutation. A selector can narrow by `scope`, `emitter`, `script_usage`, `usage_id`, or `output_node_guid`; returned nodes expose stable `node_guid`, `pin_id`, `persistent_guid`, direction, type, defaults, and links. Copy the returned node `reference` object for later edits because cloned or inherited emitters can contain the same node GUID. Stack modules also return `stack_inputs` with their exact authored names, types, visibility, and editability. Event-handler and simulation-stage stacks are resolved with their non-empty `usage_id`.

`niagara_apply_graph_edit` executes an ordered `operations` array, compiles CPU and GPU scripts once, and returns per-script diagnostics plus before/after preservation fingerprints. Saving is blocked unless the system has no compile errors, is ready to run, and retains source emitters, renderers/materials, timing and determinism, CPU/GPU targets, events, user defaults, Rapid Iteration values, module identity/enabled state, graph-node identity, and original graph-pin defaults. Removed source edges are rejected unless each edge is explicitly listed in `validation.allowed_removed_edges`. Changing a stack input from a local value to a linked parameter legitimately removes that input's Rapid Iteration constant; the caller must list every exact parameter name in `validation.allowed_removed_rapid_iteration_parameters`, while the removed edge remains independently required in `allowed_removed_edges`. A failed later operation can leave an unsaved in-memory partial mutation, reported as `partial_mutation=true`, so perform this workflow only on a duplicate.

`niagara_batch_translate` accepts `massbattle.niagara.translation_manifest.v1`. Each item declares its source, duplicate target, exact graph-edit plan, and comparison policy. The default `apply=false` performs source/target preflight only. With `apply=true`, each item runs duplicate -> exact comparison -> unsaved edit/compile -> translation comparison -> gated save. A failed item is reported, never counted as converted, and its MCP-created unsaved duplicate is discarded on a best-effort basis; a persisted package can never be removed by that rollback path.

Example shape (replace paths, graph selector, GUIDs, and pin names with values returned by the read tools):

```json
{
  "operations": [
    {
      "id": "add_batch_di",
      "op": "add_user_data_interface",
      "name": "User.NDC_BurstFx",
      "data_interface_class": "/Script/Niagara.NiagaraDataInterfaceDataChannelRead",
      "properties": {
        "Channel": "/MassBattle/Core/FxRenderer/NS_Modules/NDC_BurstFx.NDC_BurstFx"
      }
    },
    {
      "id": "insert_batch_reader",
      "op": "insert_module",
      "graph": {
        "scope": "emitter",
        "emitter": "Explosion",
        "script_usage": "ParticleSpawnScript"
      },
      "module_asset": "/Game/MassBattle/FX/Modules/NM_ReadBurstFx.NM_ReadBurstFx",
      "stack_index": 0
    },
    {
      "op": "set_stack_input",
      "node": { "operation": "insert_batch_reader" },
      "input": "Data Channel",
      "value": { "mode": "linked_parameter", "parameter": "User.NDC_BurstFx" }
    },
    {
      "op": "rewire_pin",
      "target": {
        "node_guid": "TARGET-NODE-GUID",
        "graph": {
          "scope": "emitter",
          "emitter": "Explosion",
          "script_usage": "ParticleSpawnScript",
          "usage_id": "USAGE-ID-FROM-READ-GRAPH"
        },
        "pin": "Position",
        "direction": "input"
      },
      "through_input": {
        "operation": "insert_batch_reader",
        "pin": "Original Position",
        "direction": "input"
      },
      "through_output": {
        "operation": "insert_batch_reader",
        "pin": "Batch Position",
        "direction": "output"
      }
    }
  ],
  "validation": {
    "require_ready_to_run": true,
    "require_no_warnings": false,
    "allowed_removed_edges": [],
    "allowed_removed_rapid_iteration_parameters": []
  }
}
```

Pin references accept an existing contextual node `reference` or an earlier insert operation ID plus `pin`/`pin_name`, `pin_id`, or `persistent_guid`. A bare `node_guid` is accepted only when it is unique in the system. `connect_pins` refuses to replace an occupied input unless `replace=true`; `rewire_pin` requires exactly one original source and restores the original link if either replacement connection fails. `set_stack_input` supports `local`, `linked_parameter`, `hlsl`, `dynamic_input`, and `data_interface` modes; `set_stack_inputs` applies an ordered `inputs` array to one module while reusing one Niagara editor context. Use names returned in `stack_inputs` (common display-name spacing is normalized). A local value accepts the exact `value_text` returned by `MCP_NiagaraReadGraph`, an `enum_name`, or a scalar `literal`/`value`. For `ParticleEventScript` and `ParticleSimulationStageScript`, include the returned `usage_id` in every graph selector.

## Default Style And Optional Template Workflow

The default style profile is `Resources/UnitManagementStyles/default.massbattle_unit_style.json`.
It is not a runtime feature. It is authoring context for AI and MCP tools: scan roots, unit organization rules, unit authoring defaults, and batch FX templates.
When `unit_create` does not receive `template_unit`, it reads `authoring_defaults.default_unit_template` as the default unit template. Configure that path before using default-template creation.

The following template workflow requires the indicated graph operations. For a new attached mesh system, use the dedicated Batch FX tools above. Preserve the original asset whenever making a variant.

Recommended template flow:

1. Read `style/default` with `editor_get_profile`.
2. Choose the closest template from `batch_fx_templates`, such as `mesh_burst_hit`, `sprite_explosion_burst`, or `projectile_muzzle_burst`.
3. Duplicate the template Niagara and renderer Blueprint with `effect_duplicate_asset`.
4. Disable unnecessary emitters with `niagara_set_emitter_enabled` / `niagara_delete`.
5. Write renderer, emitter data, bounds, and other UObject properties with `niagara_merge_write`.
6. Fine-tune module input pins such as Lifetime, Scale, Spawn Count, or random ranges with `niagara_set_module_pin`.
7. Preview changes to the renderer Blueprint using `batch_fx_set_renderer_defaults`. Apply after review with `dry_run=false` and read back the saved defaults.
8. Use `unit_write` to point each `FFxConfig.RendererClass` to the returned generated class path.

This pattern is similar to a code diff: templates carry most of the structure, and MCP performs small reviewable edits.
