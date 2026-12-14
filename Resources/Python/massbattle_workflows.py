"""Orchestrate the editor's reviewed simulation recipes without blocking Unreal's game thread."""

import asyncio
import math
import re
import time
from uuid import uuid4


# Admit only known command sequences. Step arguments, defaults, bindings and assertions
# come from the editor; callers cannot inject a workflow or override world selectors.
REVIEWED = {
    "session.pause_step_resume": "Sim.SetPaused Sim.Status Sim.Step Sim.SetPaused",
    "spawn.agents_two_teams": "Sim.SetSeed Spawn.Batch Spawn.Batch Sim.Step Sim.Entity.List Sim.Entity.List",
    "entity.inspect_agent": "Sim.SetSeed Spawn.Batch Sim.Step Sim.Entity.Get",
    "spatial.radius_hits": "Sim.SetSeed Spawn.Batch Sim.Step Spatial.Query",
    "damage.radial_hit": "Sim.SetSeed Spawn.Batch Sim.Step Damage.Apply Sim.Step Sim.Entity.Get",
    "damage.aoe_slow": "Sim.SetSeed Spawn.Batch Sim.Step Damage.Apply Sim.Step Debuff.List",
    "anim.play_generic_clip": "Sim.SetSeed Spawn.Batch Sim.Step Anim.Play Anim.Get Sim.Step Anim.Get",
    "anim.aim_at_point": "Sim.SetSeed Spawn.Batch Sim.Step Anim.SetExternalDrive Anim.SetAim Sim.Step Anim.GetAim Anim.ClearAim",
    "loot.spawn_drop": "Spawn.Batch Sim.Step Sim.Entity.List",
    "projectile.spawn_one": "Spawn.Batch Sim.Step Sim.Entity.List",
    "damage.point_by_handle": "Damage.Apply",
}
_READ = {"Sim.Status", "Sim.Entity.List", "Sim.Entity.Get", "Spatial.Query", "Anim.Get",
         "Debuff.List", "Anim.GetAim"}
_HANDLES = re.compile(r"[0-9]+:[0-9]+")
_REF = re.compile(r"\$\{([a-zA-Z_]\w*)\}")
_PATH = re.compile(r"\w+(?:\[\d+\]|\.\w+)*")


class WorkflowError(Exception):
    def __init__(self, code, message, **details):
        self.error = {"code": code, "message": message, **details}


def _substitute(value, names):
    if isinstance(value, dict):
        return {key: _substitute(item, names) for key, item in value.items()}
    if isinstance(value, list):
        return [_substitute(item, names) for item in value]
    if isinstance(value, str) and "$" in value:
        match = _REF.fullmatch(value)
        if not match or match[1] not in names:
            raise WorkflowError("BadBinding", f"Unexpected placeholder {value!r}.")
        return names[match[1]]
    return value


def _handles(values):
    return (isinstance(values, list) and bool(values)
            and all(isinstance(item, str) and _HANDLES.fullmatch(item)
                    and all(0 < int(part) <= 2147483647 for part in item.split(":")) for item in values))


def _prepare(recipe, params):
    steps = recipe["steps"]
    if " ".join(step["command"] for step in steps) != REVIEWED.get(recipe["id"]):
        raise WorkflowError("UnreviewedRecipe", "The editor recipe has an unreviewed command sequence.")
    names = {}
    for field in recipe["params"]:
        name = field["name"]
        value = params.get(name, field.get("default"))
        if field["type"] == "string":
            valid = isinstance(value, str) and value.strip() and "$" not in value
        elif field["type"] == "string[]":
            valid = _handles(value)
        else:
            valid = False
        if not valid or name in names:
            raise WorkflowError("InvalidArgs", f"Expected {field['type']} for params.{name}.")
        names[name] = value
    extra = sorted(set(params) - set(names))
    if extra:
        raise WorkflowError("InvalidArgs", f"Unknown parameter(s): {', '.join(extra)}.")
    available = dict(names)
    for step in steps:
        args = step["args"]
        if not isinstance(args, dict) or {"world", "worldPath", "worldIndex"}.intersection(args):
            raise WorkflowError("InvalidRecipe", "World selection belongs to the recipe invocation.")
        _substitute(args, available)
        if "bind" in step:
            name = step["bind"]
            if (step["command"] not in ("Spawn.Batch", "Sim.Entity.List", "Spatial.Query")
                    or name in available or not re.fullmatch(r"[a-zA-Z_]\w*", name)):
                raise WorkflowError("InvalidRecipe", "Invalid or duplicated handle binding.")
            available[name] = []
        for test in step.get("expect", []):
            if (not _PATH.fullmatch(test["path"]) or len(test) != 2
                    or not set(test).intersection({"equals", "notEquals", "min", "max", "contains"})):
                raise WorkflowError("InvalidRecipe", "Unsupported expectation.")
    return names


def _matches(value, op, wanted):
    if op in ("equals", "notEquals"):
        equal = value == wanted and isinstance(value, bool) == isinstance(wanted, bool)
        return equal if op == "equals" else not equal
    if op == "contains":
        return (isinstance(value, list) and wanted in value
                or isinstance(value, str) and isinstance(wanted, str) and wanted in value)
    if any(type(v) not in (int, float) or not math.isfinite(v) for v in (value, wanted)):
        return False
    return value >= wanted if op == "min" else value <= wanted


def _check(test, data, args):
    path = test["path"]
    if path in args.get("paths", []) and "values" in data:
        # Sim.Entity.Get uses one flat path/value record per handle and requested path.
        found = {row["handle"]: row["value"] for row in data["values"] if row["path"] == path}
        if not args["handles"] or any(key not in found for key in args["handles"]):
            raise WorkflowError("MissingValue", f"Missing entity values for {path}.")
        values = [found[key] for key in args["handles"]]
    else:
        value = data
        try:
            for field, index in re.findall(r"(\w+)|\[(\d+)\]", path):
                value = value[field] if field else value[int(index)]
        except (KeyError, IndexError, TypeError):
            raise WorkflowError("MissingValue", f"No value for {path}.") from None
        values = [value]
    op = next(key for key in test if key != "path")
    for actual in values:
        if not _matches(actual, op, test[op]):
            raise WorkflowError("ExpectationFailed", f"Failed assertion for {path}.",
                                expected=test, actual=actual)


def _bind(command, data):
    if command == "Spawn.Batch":
        handles = data.get("handles")
    elif command == "Sim.Entity.List":
        handles = [row["handle"] for row in data["entities"]]
    else:
        handles = [row["entity"] for row in data["results"]]
    if not _handles(handles):
        raise WorkflowError("BadBinding", f"{command} did not return live handle strings.")
    return handles


async def run_recipe(invoke, recipe_id, params, world_path, execute, timeout_seconds):
    """Preflight the entire sequence before allowing the first mutation."""
    result = {"success": False, "recipe": recipe_id, "steps": [], "effects": [], "calls": 0}
    if recipe_id not in REVIEWED:
        return dict(result, code="UnreviewedRecipe", message="Select a reviewed recipe from command_search.")
    if not isinstance(params, dict) or not 0 < timeout_seconds <= 600:
        return dict(result, code="InvalidArgs", message="Use a params object and 0 < timeout_seconds <= 600.")
    deadline = time.monotonic() + timeout_seconds
    flags = {"presentation": "silent", "confirm": "reject"}

    async def call(command, args, row=None):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise WorkflowError("Timeout", "Recipe deadline reached before the next command.")
        result["calls"] += 1
        request_id = uuid4().hex
        if row is not None:
            row["requestId"] = request_id
        try:
            response = await asyncio.wait_for(invoke(command, args, flags, request_id), remaining)
        except asyncio.TimeoutError:
            raise WorkflowError("OutcomeUnknown", f"Check operation_status for {command} before retrying.",
                                requestId=request_id) from None
        if row is not None:
            row["code"] = response.get("code")
            if response.get("message"):
                row["message"] = response["message"]
        if response.get("success") is not True or response.get("ok") is False:
            raise WorkflowError(response.get("code", "CommandFailed"),
                                response.get("message") or response.get("error") or f"{command} failed.",
                                command=command, requestId=request_id, data=response.get("data"))
        return response["data"]

    try:
        catalog = await call("Recipes.List", {"id": recipe_id})
        recipes = catalog["recipes"]
        if len(recipes) != 1 or recipes[0]["id"] != recipe_id:
            raise WorkflowError("UnknownRecipe", "No unique live recipe with this id.")
        recipe = recipes[0]
        names = _prepare(recipe, params)
        report = await call("Recipes.Validate", {"id": recipe_id})
        if report.get("valid") is not True:
            raise WorkflowError("InvalidRecipe", "Editor validation failed.", report=report)
        if not execute:
            return dict(result, success=True, code="Preview", params=names, steps=recipe["steps"],
                        notes=recipe.get("notes", ""), message="Supply execute=true to mutate a live game world.")
        status = await call("Sim.Status", {"worldPath": world_path} if world_path else {})
        if status.get("valid") is not True or not status.get("worldPath"):
            raise WorkflowError("NoWorld", "Start a game world first.", status=status)
        if world_path and status["worldPath"] != world_path:
            raise WorkflowError("WorldChanged", "Resolved world differs from the requested path.")
        if status.get("stepPending") is not False:
            raise WorkflowError("StepPending", "Wait for the active step to complete first.")
        world_path = result["worldPath"] = status["worldPath"]
        for index, step in enumerate(recipe["steps"]):
            command = step["command"]
            args = _substitute(step["args"], names)
            args["worldPath"] = world_path
            row = {"index": index, "command": command}
            result["steps"].append(row)
            data = await call(command, args, row)
            if command not in _READ:
                result["effects"].append({"step": index, "command": command, "requestId": row["requestId"]})
            if data.get("worldPath", world_path) != world_path or data.get("valid") is False:
                raise WorkflowError("WorldChanged", "The selected game world disappeared or changed.")
            row["data"] = {key: value[:10] if isinstance(value, list) else value for key, value in data.items()}
            row["truncated"] = [key for key, value in data.items() if isinstance(value, list) and len(value) > 10]
            if data.get("refused"):
                raise WorkflowError("RefusedTargets", "The command refused one or more targets.")
            if data.get("missing"):
                raise WorkflowError("MissingValue", "The command could not read every requested value.")
            if command == "Sim.Step":
                target = data["targetTick"]
                while True:
                    status = await call("Sim.Status", {"worldPath": world_path})
                    if status.get("valid") is not True or status.get("worldPath") != world_path:
                        raise WorkflowError("WorldChanged", "Lost the selected world while waiting for Sim.Step.")
                    if not isinstance(status.get("stepPending"), bool):
                        raise WorkflowError("ContractMismatch", "Sim.Status did not return a stepPending boolean.")
                    if status["stepPending"] is False:
                        if status["tick"] < target or status.get("userPaused") is not True:
                            raise WorkflowError("StepCancelled", "Simulation did not pause at the target.", status=status)
                        row["completedTick"] = status["tick"]
                        break
                    await asyncio.sleep(min(0.05, max(0, deadline - time.monotonic())))
            if "bind" in step:
                names[step["bind"]] = _bind(command, data)
            for test in step.get("expect", []):
                _check(test, data, args)
            row["verified"] = len(step.get("expect", []))
        return dict(result, success=True, code="Completed")
    except WorkflowError as exc:
        result.update(exc.error)
    except (KeyError, TypeError, IndexError, AttributeError, ValueError, OverflowError) as exc:
        result.update(code="ContractMismatch", message=f"Unexpected recipe or response shape: {exc}")
    if result["steps"]:
        result["failedStep"] = result["steps"][-1]["index"]
        result["recovery"] = "No rollback. Inspect completed effects and the failed step before retrying."
    return result
