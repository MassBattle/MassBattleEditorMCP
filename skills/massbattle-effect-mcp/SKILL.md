---
name: massbattle-effect-mcp
description: Inspect Niagara compatibility, bake a Batch FX mesh system, configure an AMassBattleFxRenderer Blueprint, or wire local projectile mesh attachments. Check live capabilities before planning graph edits or source-faithful translation.
---

# MassBattle Effect MCP

## UE 5.6 Batch FX workflow

1. Follow the project's editor ownership policy. Check `batch_fx_get_api_status()` for registered commands, argument schemas and missing IDs. Discovery uses `command_search(query="batch fx", refresh=true)`. A new server process is needed to refresh the Python tool list after installing a new server version.
2. Find assets with `effect_asset_query`. Call `batch_fx_inspect(system="/MassBattle/Core/Templates/NS_FxRendererTemplate")` to check the source. Review `data.emitters`, `userParameters`, `diagnostics` and `compatibility` with `attachedGPU`, `burst`, `meshAttachments` and `colliderBakeTemplate` reported separately. Use package paths or matching object paths.
3. For a new attached mesh system, preview `batch_fx_bake_mesh(output="/Game/FX/NS_Attached", mesh="/Game/FX/SM_Marker")`. Supply `material` to override all sections or `template` to select a compatible attached GPU source. The default template is the one shown above. The output must be a new package under `/Game/`. Preview validates inputs. Only a reviewed call with `dry_run=false` and `confirm="auto"` compiles and saves. Inspect the output and verify mesh attachment compatibility and the direct `User.ColliderPose` texture binding.
4. Read `batch_fx_read_renderer_defaults(target_class_path="/Game/FX/BP_Marker")`. A Blueprint package, object or generated class path is valid. Use a project-owned renderer Blueprint. Preserve the source when making a variant. Preview `batch_fx_set_renderer_defaults(target_class_path="/Game/FX/BP_Marker", niagara_system_path="/Game/FX/NS_Attached", mesh_attachments=true)`. Supply `ndc_burst_fx_path` if the renderer needs a channel. Omitted settings keep their values. Review the changes, then repeat with `dry_run=false` only for an authorized edit. The default saves the Blueprint. `save_assets=false` changes the loaded defaults in memory. Check `data.saved` and read the defaults back.
5. Use the returned `data.classPath` as `RendererClass` on the appropriate record. The runtime can create the renderer from the class and share its batches. No level actor is required. `subtype` is a tag and style selects a visual variant. Keep unbatched payloads empty for mesh attachment hosts.

For generic command clients, use `command_invoke` with the exact arguments from `command_describe`. The operations are `BatchFX.Inspect`, `BatchFX.ReadRenderer`, `BatchFX.ConfigureRenderer` and `ColliderFX.Bake`. Explicitly set `flags={"dryRun":true}` when previewing a raw command. Only the two Python write tools default to previews. Use a unique `request_id` for each invocation and `operation_status(request_id)` after a lost response. On `OutcomeUnknown`, read the destination before any retry. A successful preview does not prove that a package was saved or that an emitter rendered.

Before applying a renderer patch, check ownership of unsaved Blueprint edits. Saving writes the entire dirty package, even when a supplied value already matches. The Python setter requires a setting. A raw `BatchFX.ConfigureRenderer` call containing only `renderer` and `save=true` can persist earlier in-memory edits. Reserve that call for an explicitly approved package save.

### Projectile attachment ownership

Use `ProjectileSpawn.OnHitMesh` for a visual transfer on terminal Agent contact. Select `Inline` to use the enabled projectile `Visualize.RendererClass` with an optional renderer override. Select `AttachedFx` for a single matching `OnBirth.SpawnFx` entry. Enable the birth event and entry, use `AtSelf`, set `bAttached=true` and `bLockstepNetworked=false`, and put that exact renderer class in `OnHitMesh.RendererClass`. Keep the host alive through contact. The attached host must be local. Network-synchronized FX cannot be rebound.

Choose `HitBone` for the nearest posed shape, `Bone` for a named or indexed skeleton bone, `Collider` for a simulated shape, or `Entity` for the logical parent. Set `Offset` and a finite positive `LifeSpan`. The projectile must actually terminate on the entity hit. Contact transfer runs independently of damage. A visual attachment never determines a gameplay hit.

### Graph capabilities

The dedicated mesh bake creates a new system from a compatible template. It cannot reproduce arbitrary source effects. This bridge leaves general Niagara graph editing, graph comparison and manifest translation unregistered. If a task needs those operations, identify the missing editor operation and preserve the source. A working MCP connection does not add native graph APIs. The graph-specific sections below apply only to a service that explicitly advertises each required operation. Skip them for the UE 5.6 mesh bake above.

## Boundary

Treat this skill as usage guidance only. The MCP provides callable Unreal tools; this skill only decides how to combine them.

Do not describe this skill as a runtime feature, Unreal plugin, MCP server, EffectSpec, or asset. Do not place skill files in the UE project. Do not implement visual behavior inside the skill.

Treat MCP tools like compiler primitives: query, read source IR, compare, duplicate, apply an explicit edit plan, validate, and save. A manifest tool may compose those primitives for many assets, but it must not guess visual edits or hide per-item results.

## The Only Batch Meaning

Use exactly this equivalence:

```text
BatchE([C0, C1, ..., Cn]) == [E(C0), E(C1), ..., E(Cn)]
```

Change repeated per-unit effect invocation into one MassBattleFrame batch submission. Preserve `E`: emitters, renderers, materials, curves, timing, random policy, events, and visible behavior. Change only the execution/input ABI needed to consume MassBattle Burst NDC events or Attached arrays.

The source can be Niagara, Cascade, Blueprint FX, material/mesh/flipbook, or a composite Marketplace effect. Under the current MassBattleFrame Batch FX runtime, the converted visual backend is Niagara. `GPUComputeSim`, pooling, a renderer CDO write, a copied template, or a non-empty `SubType` alone is never “batch conversion.”

Choose gameplay authority before wiring the converted visual:

```text
Agent resolves damage at TimeOfHit
    -> $massbattle-instant-damage-fx

Mass projectile Entity owns travel/collision/damage/lifecycle
    -> $massbattle-projectile-authoring
```

This routing does not create a second Niagara interpretation. Launch, flight, hit, removal, aura, trail, and impact visuals all use the same source-faithful MassBattleFrame conversion contract.

Only run runtime validation within the authorization for the current task. A placed renderer is optional.

## Safety

Prefer read-only tools first. `MCP_NiagaraMergeWrite(..., bSaveAssets=false)` can still mutate loaded editor assets in memory, so use it only when the user wants an edit attempt.

`MCP_NiagaraApplyGraphEdit(..., bSaveAssets=false)` also mutates the loaded asset in memory. A failed operation reports `partial_mutation=true` when earlier operations already ran; it does not roll back the whole batch. Duplicate the source Niagara first and edit the duplicate. Saving is gated by compilation and preservation validation.

Avoid editing `MassBattleFrame` runtime code, existing Unit MCP code, or `.uasset` unit assets unless the user explicitly asks for that mutation. If another agent is editing Mass Battle or unit management, keep this workflow scoped to Niagara/effect MCP calls and report any required handoff through MCP results.

Use merge-write only for union updates. Never use merge-write to remove emitters, renderers, user parameters, modules, or array entries. Use a delete MCP for deletion.

Never translate in place. Preserve the source asset, duplicate that exact Niagara system, and edit only the duplicate. Do not substitute a visually similar template, collapse delays, replace curves with constants, remove event handlers, change CPU/GPU simulation targets, disable source modules, or shorten lifetimes unless the user explicitly approves that exact semantic difference.

Treat an optimized recreation as a separate optional artifact. Put it in a clearly named `Optimized` path and never count it as the source-faithful translation.

## Tool Map

Use these Niagara MCP tools when available:

- `MCP_NiagaraGetApiStatus()`: list Niagara MCP capabilities.
- `MCP_NiagaraQuery(QueryJson)`: find Niagara systems by path/name text.
- `MCP_NiagaraReadSummary(SystemPath, OptionsJson)`: read system, emitter, renderer, user parameter, and module summaries.
- `MCP_NiagaraReadModule(SystemPath, SelectorJson)`: read one FunctionCall module node and pins.
- `MCP_NiagaraReadGraph(SystemPath, SelectorJson)`: read system/emitter script traversals with stable node GUIDs, contextual node `reference` objects, pin IDs, directions, defaults, explicit links, and exact `stack_inputs`. Select with `scope`, `emitter`, `script_usage`, `usage_id`, or `output_node_guid`.
- `MCP_NiagaraCompareSystems(SourceSystemPath, TargetSystemPath, OptionsJson)`: compare source-neutral semantic fingerprints. Use `mode=exact` immediately after duplication and `mode=translation` after graph edits. Removed source edges are rejected unless listed in `allowed_removed_edges`.
- `MCP_NiagaraReadAll(SystemPath, OptionsJson)`: read reflected properties and all module nodes.
- `MCP_NiagaraExportText(SystemPath, OptionsJson)`: create a deterministic text dump for close reading.
- `MCP_NiagaraMergeWrite(SystemPath, PatchJson, bSaveAssets)`: union-merge property writes on `system`, `emitter_data`, or `renderer` targets.
- `MCP_NiagaraSetModulePin(SystemPath, SelectorJson, PinName, ValueText, bSaveAssets)`: set one FunctionCall module input pin default value. By default, linked pins should be treated as unsafe to overwrite unless `allow_linked=true` is explicitly passed in the selector.
- `MCP_NiagaraApplyGraphEdit(SystemPath, EditJson, bSaveAssets)`: apply an ordered graph-edit batch. Operations include `add_user_parameter`, `add_user_data_interface`, `insert_module`, `insert_assignment`, `set_module_enabled`, `set_stack_input`, bulk `set_stack_inputs`, `connect_pins`, `disconnect_pins`, `disconnect_pin`, and `rewire_pin`. `insert_assignment` adds typed targets to any selected Niagara stack without requiring a one-off module asset. The edit compiles once, waits for CPU/GPU completion, validates preservation, and saves only on success.
- `MCP_NiagaraSetEmitterEnabled(SystemPath, EmitterName, bEnabled, bSaveAssets)`: explicitly enable or disable one emitter handle.
- `MCP_NiagaraDelete(SystemPath, DeleteJson, bSaveAssets)`: explicit deletion actions such as renderer removal, user parameter removal, or destructive emitter disabling.
- `niagara_batch_translate(manifest, apply=false, save_assets=true)`: preflight or execute an explicit `massbattle.niagara.translation_manifest.v1`. It performs source read, duplicate, exact-clone comparison, graph edit, translation comparison, and gated save per item. `apply=false` is read-only and is the default.

Use these generic effect-asset and MassBattle batch-FX MCP tools when available:

- `MCP_EffectAssetQuery(QueryJson)`: find unknown Marketplace visual assets by path/name/class. Use this before assuming Niagara.
- `MCP_EffectAssetReadSummary(AssetPath, OptionsJson)`: read typed summaries for Niagara, Cascade `UParticleSystem`, material, Blueprint, or generic assets. Summaries include hard/soft dependencies, referencers when requested, and missing project dependency warnings.
- `MCP_EffectAssetExportText(AssetPath, OptionsJson)`: export a deterministic text dump for close reading.
- `MCP_EffectAssetSoftDelete(AssetPath, OptionsJson)`: plan moving unreferenced assets to trash. Default to dry-run; live asset moves are blocked unless `allow_unsafe_asset_move=true` is explicitly supplied after referencers and editor state are reviewed.
- `MCP_EffectDuplicateAsset(SourceAssetPath, NewAssetName, PackagePath, bSaveAssets)`: duplicate reference/template assets. This is additive and does not delete or rewrite the source.
- `MCP_EffectDiscardUnsavedDuplicate(AssetPath)`: rollback only a duplicate created unsaved by this MCP session. It rejects any asset package that exists on disk and is intended for failed manifest items, not general deletion.
- `MCP_BatchFxReadRendererDefaults(TargetClassPath)` reads the renderer class defaults through `BatchFX.ReadRenderer`.
- `MCP_BatchFxSetRendererDefaults` accepts the legacy renderer fields. Always pass `FlagsJson={"dryRun":true}` to preview. The complete positional legacy payload with an explicit save policy can apply immediately.

The bundled Python transport allows 5 seconds for connection and 630 seconds for a response. The editor waits 600 seconds by default. A timeout can leave the queued operation running.

Use Unit MCP only to apply an already-designed effect to a unit config. Use Niagara MCP to understand or author Niagara reference assets.

## Source translation when native graph operations are available

1. Inventory the source path with `MCP_NiagaraQuery`; record the exact source count and exclude previously generated targets.
2. Read every source with `MCP_NiagaraReadSummary`. Export text and read graphs for systems with SpawnRate curves, delayed bursts, SpawnPerUnit, ribbons, events, simulation stages, or mixed CPU/GPU emitters.
3. Treat the readback as source IR. Record lifecycle, emitter order, module order and enabled state, stack inputs, Rapid Iteration values, renderer/material bindings, event handlers, user defaults, graph edges, and dependencies.
4. Choose only the runtime protocol mapping: `Burst`, `Attached`, or `unsupported_pending_adapter`. Do not redesign the visual effect during this decision.
5. Duplicate the exact source with `MCP_EffectDuplicateAsset`. Immediately run `MCP_NiagaraCompareSystems(..., {"mode":"exact"})`; stop if it is not an exact source-neutral clone. Exact mode defaults to a structural/compile-error gate without `ready_to_run`, because a new unsaved duplicate may not have entered Niagara's compile queue yet.
6. Use `MCP_NiagaraReadGraph` before inserting or reconnecting nodes. Copy the full contextual node `reference`, stable pin identifier, and exact `stack_inputs[].name`; never infer GUIDs or pin names.
7. Apply the smallest explicit adapter edit with `MCP_NiagaraApplyGraphEdit`. Add Mass Battle inputs, adapter modules, or typed Assignment state while leaving the visual subgraph unchanged. Probe first, then list every intentional stack/visual edge removal exactly in `validation.allowed_removed_edges`. If a local stack input becomes a linked parameter, also list only that input's exact removed Rapid Iteration name in `validation.allowed_removed_rapid_iteration_parameters`; this is not a blanket permission to lose other constants.
8. Run `MCP_NiagaraCompareSystems(..., {"mode":"translation"})`. Reject undeclared edge removal, source module disablement, changed source pin defaults, timing/curve changes, renderer/material changes, lost events, or simulation-target changes.
9. Save only after the graph-edit compile barrier, readiness, preservation, and translation comparison pass. Translation mode requires `ready_to_run` by default. Reload and compare again.
10. Validate behavior in a paired test scene: original and translation receive the same transforms, parameters, seed policy, and trigger times. Capture synchronized frames or SimCache evidence. Report any difference; never label an untested result “perfect”.

For many systems, build one explicit `massbattle.niagara.translation_manifest.v1`. Run `niagara_batch_translate(..., apply=false)` first, review every source/target/edit/comparison entry, then run with `apply=true`. A failed item is not counted as converted; the batch tool attempts to discard its MCP-created unsaved duplicate and reports the cleanup result.

## Runtime Translation Gates

Treat a successful graph compile as necessary but insufficient. Niagara can compile an inserted object-backed Data Interface whose required asset property is still `None`, then complete the system at age zero during proxy initialization.

- After inserting any module with a Data Interface input, set the DI explicitly with `set_stack_input` in `data_interface` mode and `properties`, even when the module asset appears to have a default. Immediately read the inserted node back and assert the exact object path. For the Burst adapter, require `Data Channel = /MassBattle/Core/FxRenderer/NS_Modules/NDC_BurstFx.NDC_BurstFx`.
- Search the PIE log for `Error initializing data interface` and `Error initializing data interfaces`. Any match fails the runtime gate.
- Inspect `SystemState` before native Burst lowering. A source system can legitimately end before the NDC listener reaches its first consumable frame. Keep the untouched Exact artifact, and if required add only a manifest-declared scheduler window extension to the Native artifact. Allow only the exact RI parameter through `validation.allowed_rapid_iteration_parameter_changes` (for example `Constants.SystemState.Loop Duration`); never use a broad timing allowlist.
- In the paired Demo, require every Source/Exact pair to become active. For every Native item require a valid batch component, advancing system age, correct `User.EnableBurstFx`/`User.SubType` handshake, no DI initialization error, and actual particles. If CPU particle counts cannot observe a GPU emitter, require synchronized viewport or SimCache evidence instead.
- Emit a per-asset runtime JSON report. Count the batch complete only when the source inventory count, structural conversion count, Demo trigger count, and runtime-pass count all match.

## Source-Faithful Translation Contract

A faithful target may add adapter parameters, adapter modules, and declared adapter edges. It must preserve all source visual behavior outside that allowlist. This is analogous to compiler lowering: change the execution ABI, not the program's intended output.

A scheduler-only compatibility change is permitted only when the runtime ABI itself needs it (for example, keeping a very short one-shot system alive until the first NDC read). Record the exact old/new value and reason, constrain validation to that named parameter, keep an untouched Exact artifact, and prove in PIE that the visual/particle graph still matches. Do not treat this as permission to simplify authored timing.

Classify unsupported semantics explicitly. Delayed SpawnRate curves, per-unit motion spawning, ribbon continuity, cross-emitter events, and attached ownership can require dedicated adapter state. Do not compress them into an immediate burst. Add the missing adapter/MCP primitive or mark the item blocked.

For `SpawnPerUnit`, distinguish per-controller state from emitter scheduling. `insert_assignment` can preserve a separate remainder, movement threshold, probability decision, and desired count on every attached controller particle. It does not make the visual emitter spawn that variable count per controller. Stock `SpawnParticlesFromOtherEmitter` still computes one emitter-level `SpawnRemainder` and one `SpawnInfo`, then optionally multiplies a common count by the controller count. That is equivalent only when every controller has the same schedule. Do not replace distance-based spawning with a fixed common rate, overspawn-and-kill pool, or ribbon template and call it faithful. Require an adapter that emits the exact union of per-controller counts and interpolation times; otherwise classify the item `blocked_by_runtime_abi` and keep any approximation separate.

Keep three artifacts when useful:

- `Source`: untouched Marketplace asset.
- `Faithful`: source duplicate plus minimal Mass Battle protocol adapter.
- `Optimized`: optional hand-authored recreation, stored separately and labeled non-equivalent until visual regression tests pass.

## Optional Non-Acceptance Approximation

Use templates only for a new effect or an explicitly requested optimized recreation. Store the result under an `Optimized` or `Approx` path, label it non-equivalent, and never count it toward the source conversion inventory or acceptance total.

1. Read the default style profile with Unit Editor MCP: `MCP_EditorGetProfile("style", "default")`.
2. Inspect `batch_fx_templates` and choose the closest reference:
   - `mesh_burst_hit`: visible MeshRenderer hit/death burst for proving the batch path.
   - `sprite_explosion_burst`: existing batched explosion/fire reference.
   - `projectile_muzzle_burst`: attack/muzzle reference.
3. Duplicate the template Niagara and renderer Blueprint with `MCP_EffectDuplicateAsset`.
4. Keep or disable emitters according to the template's `keep_emitters` / `disable_emitters`.
5. Use `MCP_NiagaraMergeWrite` for bounds, renderer properties, sim target, and other UObject properties.
6. Use `MCP_NiagaraSetModulePin` for module-level visual parameters such as lifetime, scale, spawn count, random ranges, or color constants.
7. Configure the renderer Blueprint CDO with `MCP_BatchFxSetRendererDefaults`; make sure its NDC asset matches the Niagara graph's NDC reader modules.

## Marketplace FX Source Mapping

When the source effect type is unknown:

1. Use `MCP_EffectAssetQuery` over the purchased pack path with broad classes first, e.g. Niagara, Cascade, Blueprint, material, static mesh, and texture.
2. Use `MCP_EffectAssetReadSummary` or `MCP_EffectAssetExportText` on likely entry assets. For Cascade fire/explosion effects, read emitter/module structure and material dependencies.
3. Decide whether the protocol mapping is `Burst`, `Attached`, or blocked pending a dedicated adapter.
4. Explosion, hit sparks, muzzle flash, and death fire burst should usually be `Burst` through `NDC_BurstFx`.
5. Aura, burning status loop, weapon trail, and selection aura should usually be `Attached` through `LocationArray_Attached` and persistent ID arrays.
6. Duplicate the exact Marketplace source with `MCP_EffectDuplicateAsset`; do not start from a Mass Battle visual template. Verify the duplicate with `MCP_NiagaraCompareSystems(..., {"mode":"exact"})`.
7. Read the duplicate with `MCP_NiagaraReadGraph`, then insert/link only the Mass Battle protocol adapter with `MCP_NiagaraApplyGraphEdit`. Preserve emitter/renderer/material/curve/timing/sim-target/event behavior and original module enabled states. It must consume MassBattle batch inputs:
   - Burst: `NDC_BurstFx` fields `BurstLocation`, `BurstOrientation`, `BurstScale`, `SubType`, `Style`.
   - Attached: `LocationArray_Attached`, `OrientationArray_Attached`, `ScaleArray_Attached`, `IsHiddenArray_Attached`, `NiagaraIDIndex_Attached`, `NiagaraIDAcquireTag_Attached`, optional `StyleArray_Attached`.
8. Duplicate `BP_FxRendererTemplate` with `MCP_DuplicateClassAsset` or a generic asset duplicate, then call `MCP_BatchFxSetRendererDefaults`.
9. Read back the generated class path and confirm the Blueprint defaults.
10. For Burst, verify the Niagara system and its matching `NDC_BurstFx` channel.
11. Use Unit MCP to merge a `FFxConfig` into `Hit.SpawnFx`, `Death.SpawnFx`, `Appear.SpawnFx`, `Attack.SpawnFx`, or `Select.SpawnOnSelected.SpawnFx`.
12. For `FFxConfig`, leave unbatched assets empty and set `RendererClass`, `bAttached`, `Delay`, `LifeSpan`, and `Transform`. Inspect the schema for the optional `SubType_Index` and `StyleType_Index` fields.
13. Run translation comparison and paired visual validation before counting the item as converted. If the existing Mass Battle payload cannot express source timing or ownership semantics, report the missing field/adapter instead of changing the effect.

## Merge Write Shape

Prefer explicit patches:

```json
{
  "patches": [
    {
      "target": "system",
      "property": "WarmupTime",
      "value": 0.15
    },
    {
      "target": "emitter_data",
      "emitter": "Sparks",
      "property": "SimTarget",
      "value_text": "GPUComputeSim"
    },
    {
      "target": "renderer",
      "emitter": "Sparks",
      "renderer_index": 0,
      "property": "bIsEnabled",
      "value": true
    }
  ]
}
```

Use `value_text` for enum, struct, object, or array import text when scalar JSON is ambiguous.

## Graph Edit Shape

Use one ordered batch so newly inserted nodes can be referenced by operation ID:

```json
{
  "operations": [
    {
      "id": "batch_reader",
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
      "node": { "operation": "batch_reader" },
      "input": "Data Channel",
      "value": { "mode": "linked_parameter", "parameter": "User.NDC_BurstFx" }
    },
    {
      "op": "connect_pins",
      "from": { "operation": "batch_reader", "pin": "Batch Position", "direction": "output" },
      "to": {
        "node_guid": "GUID-FROM-READ-GRAPH",
        "graph": {
          "scope": "emitter",
          "emitter": "Explosion",
          "script_usage": "ParticleSpawnScript",
          "usage_id": "USAGE-ID-FROM-READ-GRAPH"
        },
        "pin_id": "PIN-ID-FROM-READ-GRAPH"
      }
    }
  ],
  "validation": {
    "require_ready_to_run": true,
    "require_no_warnings": false
  }
}
```

Add a user data interface with `add_user_data_interface` and `name`, `data_interface_class`, and optional `properties`. Add typed state with `insert_assignment`, a graph selector, `stack_index`, and a non-empty `targets` array whose entries contain `name`, `type`, and optional `default`. Reference the created Assignment by operation ID and set each target with `set_stack_input`. Supported Assignment types include bool, int, float, vec2/3/4, position, quaternion, and color.

`set_stack_input` supports `local`, `linked_parameter`, `hlsl`, `dynamic_input`, and `data_interface`; address inputs with names returned in `stack_inputs`. The `hlsl` mode accepts an expression such as `Particles.Age`, not a full `return Particles.Age;` statement. For `local`, prefer round-tripping the exact `value_text` from `MCP_NiagaraReadGraph`; `enum_name` and scalar `literal`/`value` are also accepted. Use `rewire_pin` with `target`, `through_input`, and `through_output` when an existing linked visual input must flow through a new per-event transform; it requires exactly one original source and restores the original link if the replacement fails. `connect_pins` requires `replace=true` before replacing an occupied input. Always include the returned `usage_id` when selecting `ParticleEventScript` or `ParticleSimulationStageScript`; those stacks can have several instances of the same script usage.

```json
{
  "id": "controller_state",
  "op": "insert_assignment",
  "graph": {
    "scope": "emitter",
    "emitter": "MB_BatchController_Attached",
    "script_usage": "ParticleUpdateScript"
  },
  "stack_index": -1,
  "targets": [
    {"name": "Particles.MB_SpawnRemainder", "type": "float", "default": "0.0"}
  ]
}
```

For an object-backed DI, use a concrete property write rather than assuming insertion copied a template value:

```json
{
  "op": "set_stack_input",
  "node": { "operation": "burst_init" },
  "input": "Data Channel",
  "value": {
    "mode": "data_interface",
    "properties": {
      "Channel": "/MassBattle/Core/FxRenderer/NS_Modules/NDC_BurstFx.NDC_BurstFx"
    }
  }
}
```

The preservation gate compares system/emitter timing and determinism settings, emitters, renderer/material properties, CPU/GPU sim targets, event handlers, existing user-parameter defaults, Rapid Iteration values, pre-existing module identity/enabled state, graph-node identity, and original graph-pin defaults. It reports edge diffs and rejects removed source edges unless they exactly match `validation.allowed_removed_edges` (or the caller explicitly uses the unsafe `allow_removed_edges=true`). A local-to-linked stack-input edit may remove only exact Rapid Iteration parameters declared in `validation.allowed_removed_rapid_iteration_parameters`; removed edges are still checked separately. Niagara can regenerate a duplicated pin's `PersistentGuid` during compilation; compare its stable node-local ordinal, direction, name, defaults, and edges rather than treating that generated GUID alone as authored semantics. Saving is blocked on compile errors, failed preservation, undeclared edge removal, undeclared Rapid Iteration removal, or a not-ready system.

Translation comparison canonicalizes the source and target root object/package paths before fingerprinting, so an exact duplicate can match despite living in a new package. `mode=exact` permits no semantic additions. `mode=translation` permits additive adapter parameters/modules/edges while requiring all source semantics to remain present.

## Translation Manifest Shape

Use one reviewed edit plan per source; never apply one guessed plan to heterogeneous systems:

```json
{
  "schema": "massbattle.niagara.translation_manifest.v1",
  "stop_on_error": true,
  "items": [
    {
      "id": "tank_main_muzzle",
      "source_system_path": "/Game/ArmyVFX/Niagara/MuzzleFlash/NS_MuzzleFlash_Tank_Maingun_1.NS_MuzzleFlash_Tank_Maingun_1",
      "new_asset_name": "NS_MB_MuzzleFlash_Tank_Maingun_1_Faithful",
      "package_path": "/Game/ArmyVFX/MassBattleMapped/Muzzle",
      "edit": {
        "operations": [],
        "validation": {
          "require_ready_to_run": true,
          "allowed_removed_edges": [],
          "allowed_removed_rapid_iteration_parameters": []
        }
      },
      "comparison": {
        "mode": "translation",
        "allowed_removed_edges": []
      }
    }
  ]
}
```

An empty edit is useful for validating the exact-duplicate pipeline but is not a completed batch conversion. Count an item only after its adapter operations, renderer configuration, runtime trigger test, and paired visual test pass.

## Delete Shape

Examples:

```json
{"type": "renderer", "emitter": "Sparks", "renderer_index": 0}
```

```json
{"type": "user_parameter", "name": "User.ImpactColor"}
```

```json
{"type": "disable_emitter", "emitter": "Smoke"}
```

## Mass Battle Use

Use Effect/Niagara MCP to translate the source visual into the current MassBattleFrame Niagara batch backend. Use Unit MCP, Projectile MCP, and level tools only for gameplay ownership, configuration references, renderer placement, and runtime triggering.

If the existing Burst/Attached ABI cannot express a source behavior, identify the exact missing adapter or runtime field and report `blocked_by_runtime_abi`. Do not bypass the batch interface, simplify the effect, or invent an unrelated MCP and call the conversion complete.
