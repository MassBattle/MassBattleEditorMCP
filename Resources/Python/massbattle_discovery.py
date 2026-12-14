"""Local ranking over the current editor contract, intent catalog, recipes and registered tools."""

import asyncio
import json
import re
import time
from pathlib import Path

from massbattle_workflows import REVIEWED


_VOCABULARY = json.loads(Path(__file__).with_name("massbattle_aliases.json").read_text(encoding="utf-8"))
_ALIASES = _VOCABULARY["aliases"]
_TOKENS = _VOCABULARY["tokens"]
_CHINESE = re.compile("|".join(sorted((key for key in _TOKENS if not key.isascii()), key=len, reverse=True)))
_STOP = set(("i how can do to on a the an my for what is at in of with and it by please want "
             "are does did me us you we our your could would should will be been which this that "
             "if just like need tell about some from there much many actually then again right all").split())
_QUESTION = re.compile(r"\b(?:what|which|how (?:fast|much|many)|where|whether|will)\b")
_NEGATED_WRITE = re.compile(r"\b(?:without|never|do not|don.t)\s+(?:apply|modify|edit|sav|writ|chang|overwrit|delet|bak)")
_READ = set("get list describe query validate preview inspect plan status find check".split())
_WRITE = set("set increase decrease save delete create apply clear remove add patch duplicate bake generate".split())
_CONTEXT = set("agent unit config projectile loot sim live panel current creator".split())
_ACTIONS = (_READ - {"status"}) | {"set", "increase", "decrease"}
_READ_IDS = {"Blueprint.Graph", "Blueprint.Skeleton", "Blueprint.DescribeTraceNode", "Sim.Status", "Config.Intents", "ATT.Probe", "BatchFX.Inspect",
             "Bake.Inspect", "Bake.Validate", "MoveBench.Status", "Sim.BodyPoses",
             "Creator.PlanGenerate", "Recipes.Validate", "Spatial.Query", "Recipes.List"}
# A plan can be the object of a write (unit_apply_plan). Only reviewed tools may
# be called from a read search, including previews that never modify assets.
_READ_TOOLS = {
    "massbattle_ping", "operation_status",
    "unit_get_api_status", "unit_list", "unit_get", "unit_get_schema", "unit_find_assets",
    "unit_plan_write", "unit_preview_plan",
    "projectile_get_api_status", "projectile_list", "projectile_query", "projectile_get",
    "projectile_get_schema", "projectile_validate",
    "style_summarize_units", "style_plan_organize_units",
    "editor_get_status", "editor_list_profiles", "editor_get_profile",
    "editor_plan_create_vat_unit", "editor_validate_create_vat_unit", "editor_plan_create_vat_unit_from_selection",
    "editor_inspect_actor_assembly", "editor_inspect_vat_animation", "editor_plan_create_vat_unit_from_actor",
    "editor_plan_organize_unit_assets",
    "effect_asset_get_api_status", "effect_asset_query", "effect_asset_read_summary",
    "batch_fx_get_api_status", "batch_fx_inspect", "batch_fx_read_renderer_defaults",
}


_BATCH_COMMAND = {
    "batch_fx_inspect": "BatchFX.Inspect",
    "batch_fx_read_renderer_defaults": "BatchFX.ReadRenderer",
    "batch_fx_set_renderer_defaults": "BatchFX.ConfigureRenderer",
    "batch_fx_bake_mesh": "ColliderFX.Bake",
}
_PREVIEW_FIRST = {"Creator.BakeStandard", "Creator.BakeComposite", "MeshPrep.PatchAnimSets", "MoveBench.Run"}


def _routes(terms):
    """Return domain hints only. A hint never adds a tool to the live catalog."""
    cloth = bool(terms & {"cloth", "cape", "garment"})
    if (terms & {"blueprint", "pin", "node"} and terms & {"trace", "sweep", "collision"}
            or {"trace", "entity"} <= terms or {"trace", "agent", "bone"} <= terms):
        return ["Blueprint.DescribeTraceNode"]
    if "capture" in terms and terms & {"debugger", "agent", "status", "start", "stop", "cancel"}:
        return ["Debugger.Capture"]
    if {"mesh", "attachment"} <= terms or {"batch", "fx"} <= terms and "template" in terms:
        return ["BatchFX.Inspect", "batch_fx_get_api_status"]
    if ("bench" in terms or terms & {"benchmark", "performance"}
            or terms in ({"pbd"}, {"physics"}, {"pie"})):
        if terms & {"stop", "cancel"}:
            return ["MoveBench.Cancel", "MoveBench.Status"]
        if terms & {"status", "progress"}:
            return ["MoveBench.Status"]
        return ["MoveBench.Run", "MoveBench.Status"]
    # "Resume" also describes unpausing a simulation. Require network context for recovery.
    if (terms & {"resync", "resynchronization"}
            or terms & {"network", "net"} and terms & {"resume", "recover", "recovery", "reconnect"}):
        return ["Debugger.GetState"]
    if terms & {"job", "task", "request", "operation"} and terms & {"progress", "status"}:
        return ["operation_status"]
    if terms & {"bone", "skeletal", "body"} and not terms & {"asset", "product", "bake", "binding", "cloth", "cape"}:
        if "pose" in terms:
            return ["Sim.BodyPoses", "Spatial.Query"]
        if terms & {"trace", "hit", "collision", "detection"}:
            return ["Spatial.Query", "Sim.BodyPoses"]
    if terms & {"clip", "animset", "others"} and terms & {"add", "increase", "patch", "reorder", "rename",
                                                         "duplicate", "remove", "replace", "incremental"}:
        return ["MeshPrep.PatchAnimSets", "MeshPrep.GetAnimSets"]
    if "product" in terms or terms & {"binding", "crc", "xyz"} or (
            terms & {"verify", "validate", "get", "inspect", "query"} and (cloth or terms & {"ragdoll", "bake"})):
        if "bake" not in terms or not cloth or terms & {"binding", "product", "crc", "xyz"}:
            if terms & {"verify", "validate"}:
                return ["Bake.Validate", "Bake.Inspect"]
            return ["Bake.Inspect", "Bake.Validate"]
    if "bake" in terms or "preflight" in terms:
        if terms & {"composite", "assembly"} or cloth and "att" not in terms:
            return ["Creator.BakeComposite", "Bake.Inspect"]
        if terms & {"att", "standard", "headless", "mesh"}:
            return ["Creator.BakeStandard", "Bake.Inspect"]
    return []


def _hints(hit, terms, commands, routes):
    key = hit["id"]
    call = hit.get("call", {})
    if key == "Debugger.Capture" and call.get("tool") == "command_describe":
        if "start" in terms:
            hit["hint"] = "Starting capture modifies debugger state. Supply action=start and agent=Index:Serial after authorization."
        elif terms & {"cancel", "stop"}:
            hit["hint"] = "Use action=cancel with the exact id returned by the authorized capture."
    if call.get("tool") != "command_invoke" or key not in commands:
        return
    fields = {arg["name"] for arg in commands[key].get("args", [])}
    cloth = bool(terms & {"cloth", "cape", "garment"})
    if key == "Blueprint.DescribeTraceNode":
        node = "TraceAgentBones" if terms & {"bone", "skeletal"} else "TraceEntity"
        options = {"node": node}
        if "sweep" in terms:
            if "capsule" in terms:
                options["shape"] = "CapsuleSweep"
            elif "box" in terms:
                options["shape"] = "BoxSweep"
        if not terms & {"projectile", "loot", "obstacle"}:
            options["target"] = "Agent"
        call["args"] = {name: value for name, value in options.items() if name in fields}
        hit["missing"] = [name for name in hit["missing"] if name not in call["args"]]
    if key == "Debugger.Capture":
        call["args"]["action"] = "status"
        hit["missing"] = [name for name in hit["missing"] if name != "action"]
        if "id" in fields and "id" not in hit["missing"]:
            hit["missing"].append("id")
    if key in ("Bake.Inspect", "Bake.Validate"):
        bone_query = bool(terms & {"bone", "skeletal"} and terms & {"query", "trace", "hit"})
        for name, wanted in (("requireCloth", cloth), ("requireQuery", bone_query),
                             ("requireRagdoll", "ragdoll" in terms), ("crc", "crc" in terms),
                             ("details", bool(terms & {"details", "clip", "animset", "combination"}))):
            if wanted and name in fields:
                call["args"][name] = True
    if key in ("Creator.BakeStandard", "Creator.BakeComposite"):
        if key == "Creator.BakeStandard" and "att" in terms and "attPath" in fields:
            hit["missing"] = list(dict.fromkeys([*hit["missing"], "attPath"]))
        if "Bake.Inspect" in commands:
            follow = commands["Bake.Inspect"]
            extra = {"requireCloth": True} if cloth and any(
                arg["name"] == "requireCloth" for arg in follow.get("args", [])) else {}
            hit["followUp"] = {"after": "successful generation", "missing": ["asset"],
                               "source": "AgentConfig or renderer from outputs",
                               "call": {"tool": "command_invoke", "command_id": "Bake.Inspect", "args": extra}}
    if key == "Spatial.Query" and key in routes and "bones" in fields:
        call["args"]["bones"] = True
        hit["missing"] = list(dict.fromkeys([*hit["missing"], "agent", "boneShape"]))
    if key == "BatchFX.Inspect" and key in routes:
        purpose = "colliderBakeTemplate" if "template" in terms else "meshAttachments"
        if "purpose" in fields:
            call["args"]["purpose"] = purpose
        else:
            hit["hint"] = "This editor returns the whole matrix. Read data.compatibility." + purpose
    if key == "MoveBench.Run" and "MoveBench.Status" in commands:
        hit["followUp"] = {"after": "authorized run", "call": {"tool": "command_describe",
                                                              "command_id": "MoveBench.Status"}}


def _words(value):
    # Split identifiers before folding case so that MoveSpeed and VATTextures remain searchable.
    # Keep dimensions intact in both Loco2D and standalone 2D.
    value = re.sub(r"(?<!\d)([12])[Dd](?![A-Za-z0-9])", r" \1d ", value)
    value = re.sub(r"(?i)\b(?:eight|8)[ -]?(?:ways?|directional|directions?)\b", "2d", value)
    value = re.sub(r"(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])", " ", value)
    value = _CHINESE.sub(lambda m: " " + _TOKENS[m[0]] + " ", value)
    return [word for token in re.findall("[a-z0-9]+", value.lower())
            for word in _TOKENS.get(token, token).split() if word not in _STOP]


def _normal(value):
    return " ".join(_words(value))


def _readable(key, dedicated):
    # destructive=false also describes many runtime mutations.
    if dedicated:
        return key in _READ_TOOLS
    return key in _READ_IDS or key.rsplit(".", 1)[-1].startswith(("Get", "List", "Describe", "Read", "Validate"))


class Catalog:
    def __init__(self, commands, intents, recipes, tools):
        self.commands = {row["id"]: row for row in commands}
        self.entries = []
        for row in commands:
            self._add("command", row, row["id"], row.get("summary", ""), row.get("args", []))
        for row in intents:
            self._add("intent", row, row["id"], row.get("goal", ""), [])
        for row in recipes:
            self._add("recipe", row, row["id"], row.get("goal", ""), row.get("params", []))
        for tool in tools:
            if tool.name.startswith("command_") or tool.name == "recipe_run":
                continue
            if tool.name in _BATCH_COMMAND and _BATCH_COMMAND[tool.name] not in self.commands:
                continue
            schema = tool.inputSchema
            args = [{"name": name, "required": name in schema.get("required", [])}
                    for name in schema.get("properties", {})]
            self._add("tool", {}, tool.name, tool.description or "", args)

    def _add(self, kind, row, key, summary, args):
        paths = [step["path"] for step in row.get("steps", []) if "path" in step]
        primary = [key, row.get("title", ""), *_ALIASES.get(key, [])]
        words = set(_words(" ".join(primary + row.get("tags", []) + paths)))
        if kind == "intent" and row["class"] == "Agent":
            # Unit is a configuration type hint here, not a synonym for every live entity.
            words.add("unit")
        primary_words = set(_words(" ".join([key, *_ALIASES.get(key, [])])))
        arg_names = set(_words(" ".join(arg["name"] for arg in args)))
        details = set(_words(summary + " " + " ".join(arg.get("doc", "") for arg in args)))
        self.entries.append((kind, key, row, args, paths, primary, primary_words, words, arg_names, details, summary))

    def search(self, query, target="", limit=5, mode="auto"):
        if not query.strip() or len(query) > 512 or mode not in ("auto", "read", "write") or not 1 <= limit <= 10:
            return {"success": False, "code": "InvalidArgs",
                    "error": "Supply query (1..512 chars), mode auto/read/write and limit 1..10."}
        raw = query.strip().casefold()
        phrase = _normal(query)
        terms = set(phrase.split())
        identifiers = set(re.findall(r"[a-z0-9]+(?:[._][a-z0-9]+)+", raw))
        routes = _routes(terms) if not identifiers else []
        if "Spatial.Query" in routes and not any(
                arg["name"] == "bones" for arg in self.commands.get("Spatial.Query", {}).get("args", [])):
            routes.remove("Spatial.Query")
        focused_route = bool(routes and (routes[0] in {"Spatial.Query", "Sim.BodyPoses", "Debugger.GetState",
                                                      "Blueprint.DescribeTraceNode", "Debugger.Capture"}
                                        or routes[0].startswith("MoveBench.") and terms & {"benchmark", "bench"}))
        # Questions about existing values should read the asset. Keep a bare field path
        # as a schema lookup, and give explicit no-write language precedence over verbs.
        value_request = bool(terms & {"current", "get", "query"}) or bool(_QUESTION.search(raw))
        read = mode == "read" or (mode == "auto" and (
            bool(terms & _READ) or bool(_NEGATED_WRITE.search(raw)) or bool(_QUESTION.search(raw))
            or (value_request and not terms & _WRITE)))
        preview_patch = "preview" in terms and bool(terms & _WRITE) and mode != "read"
        write = mode == "write" or (mode == "auto" and not read and bool(terms & _WRITE))
        topics = (terms - _ACTIONS) or terms
        subject = topics - _CONTEXT
        unexplained = re.search(r"[\u4e00-\u9fff]{2,}", _CHINESE.sub(" ", query))
        context_only = not subject and unexplained and not terms & (_READ | _WRITE)
        focus = set(_words(target))
        unspecified_read = read and terms == {"get"} and not focus
        classes = (focus or terms) & {"agent", "projectile", "loot"}
        if not classes and "unit" in (focus or terms):
            classes.add("agent")
        results = []
        for kind, key, row, args, paths, primary, primary_words, words, arg_names, details, summary in self.entries:
            exact = raw == key.casefold() or key.casefold() in identifiers
            path = next((p for p in paths if p.casefold() in identifiers or p.casefold() == raw), None)
            if kind == "intent" and classes and row["class"].lower() not in classes:
                continue
            direct_alias = raw in (s.casefold() for s in primary)
            readable = kind in ("recipe", "intent") or (not row.get("destructive") and _readable(key, kind == "tool"))
            if key == "Debugger.Capture":
                readable = not terms & {"start", "stop", "cancel"} and any(arg["name"] == "action" for arg in args)
            routed = key in routes
            preview = routed and key in _PREVIEW_FIRST and row.get("supportsDryRun") and mode == "auto"
            if read and not readable and not exact and not preview:
                continue
            if routes and not routed and not exact and (focused_route or not readable):
                continue
            # Adding samples edits an existing option. Only suggest creating another
            # option when the request explicitly names that operation.
            if key == "MeshPrep.Loco.AddItem" and not exact:
                if not terms & {"add", "create", "new"} or not terms & {"variant", "option", "item"}:
                    continue
            if not routed and not exact and not direct_alias and not path:
                if context_only or unspecified_read:
                    continue
                # A class, panel or target hint alone cannot support a hit on a specific task.
                if subject and not subject.intersection(words | arg_names | details):
                    continue
                # Enumerating a class does not express a field-level intent.
                if kind == "intent" and not subject.intersection(words):
                    continue
            core = topics & words
            secondary = (topics - core) & arg_names
            weak = (topics - core - secondary) & details
            if not routed and not exact and not direct_alias and not path and not (core or secondary or weak):
                continue
            score = 16 * len(core) + 6 * len(secondary) + 2 * len(weak)
            score += 8 * len(focus & words) + 8 * len(topics & primary_words)
            if terms and terms <= words:
                score += 18
            if topics and topics <= words:
                score += 12
            if focus and focus <= words:
                score += 12
            if (read and readable) or (write and not readable):
                score += 6
            if not write and readable:
                score += 2
            id_words = set(_words(key))
            # A requested domain (e.g. sim) disambiguates shared subjects such as speed.
            score += 12 * len(topics & id_words & _CONTEXT)
            score += 6 * len(terms & id_words & (_READ | _WRITE))
            if subject and subject <= id_words:
                score += 10
            if subject and subject <= primary_words:
                score += 12
            if kind == "intent" and not path and subject <= primary_words:
                score += 10
            if kind == "intent" and ("agent" in classes and row["class"] == "Agent"):
                score += 6
            if kind == "recipe" and "recipe" not in terms:
                score -= 9
            if kind == "intent" and not direct_alias and not path and len(terms) == 1 and terms <= _CONTEXT:
                continue
            if kind == "intent" and (write or read) and topics.intersection(words):
                score += 8
            # Exact aliases outrank long summaries that happen to mention many terms.
            matched = next((v for v in primary if v and
                            (raw == v.casefold() or (phrase and v.isascii() and phrase == _normal(v)))), None)
            if matched:
                score += 80 if direct_alias else 70
            if routed:
                score += 500 - routes.index(key) * 200
            if exact or path:
                score += 1000 if exact else 600
            if score <= 0:
                continue
            reason = path or matched or ", ".join(sorted(core | secondary | weak)) or "Task matches the registered command family"
            hit = {"kind": kind, "id": key, "reason": reason, "summary": summary[:200]}
            if kind == "intent":
                hit["fields"] = paths[:8]
                hit["class"] = row["class"]
                if write or preview_patch:
                    name = "Config.ApplyPatch"
                else:
                    name = "Config.Get" if value_request else "Config.Describe"
                if name not in self.commands:
                    name = "Config.Intents"
                if name == "Config.Describe" and paths:
                    inputs = {"class": row["class"], "path": path or paths[0]}
                elif name == "Config.Get":
                    inputs = {"paths": [path] if path else paths[:8]}
                elif name == "Config.ApplyPatch":
                    inputs = {"commit": False}
                else:
                    name, inputs = "Config.Intents", {"id": key}
                if name not in self.commands:
                    continue
                hit["call"] = {"tool": "command_invoke", "command_id": name, "args": inputs}
                hit["missing"] = [arg["name"] for arg in self.commands[name].get("args", [])
                                  if arg.get("required") and arg["name"] not in inputs]
                hit["effect"] = "preview" if name == "Config.ApplyPatch" else "read"
            elif kind == "recipe":
                if "Recipes.List" not in self.commands:
                    continue
                hit["call"] = {"tool": "command_invoke", "command_id": "Recipes.List", "args": {"id": key}}
                hit["missing"] = []
                runnable = (key in REVIEWED and " ".join(s["command"] for s in row["steps"]) == REVIEWED[key]
                            and "Recipes.Validate" in self.commands and "Sim.Status" in self.commands
                            and all(s["command"] in self.commands for s in row["steps"]))
                if runnable:
                    hit["call"] = {"tool": "recipe_run", "recipe_id": key, "execute": False, "params": {}}
                    hit["missing"] = ["params." + arg["name"] for arg in args if arg.get("required")]
                hit["effect"] = "preview" if runnable else "read"
            else:
                hit["missing"] = [arg["name"] for arg in args if arg.get("required")]
                hit["effect"] = "read" if readable else "mayModify"
                if kind == "tool":
                    if not readable and not (write or direct_alias or exact):
                        continue
                    if not readable and (read or not (write or exact)):
                        hit["clarify"] = "Confirm the write and its destination before using this tool."
                    else:
                        hit["call"] = {"tool": key}
                        if key in ("batch_fx_set_renderer_defaults", "batch_fx_bake_mesh"):
                            hit["call"]["dry_run"] = True
                            hit["effect"] = "preview"
                else:
                    hit["call"] = {"tool": "command_invoke", "command_id": key, "args": {}}
                    hit["requiresPanels"] = row.get("requiredPanels") or (
                        [row.get("requiredPanel") or row["panel"]] if row.get("requiresPanelOpen") else [])
                    hit["destructive"] = row.get("destructive", False)
                    hit["supportsDryRun"] = row.get("supportsDryRun", False)
                    if key.startswith("MeshPrep.Loco2D.") and key != "MeshPrep.Loco2D.List":
                        hit["missing"] = list(dict.fromkeys([*hit["missing"], "set", "item"]))
                    if not readable and (key == "Debugger.Capture" or (read and not preview) or (key in _PREVIEW_FIRST and not hit["supportsDryRun"])
                                         or key == "MoveBench.Cancel" and not (write or exact)):
                        hit["call"] = {"tool": "command_describe", "command_id": key}
                        hit["missing"] = []
                        hit["effect"] = "read"
                    elif not readable and hit["supportsDryRun"]:
                        hit["call"]["flags"] = {"dryRun": True}
                        hit["effect"] = "preview"
                    elif not readable and (not (write or exact) or (not focus and phrase == "bake")):
                        hit["call"] = {"tool": "command_describe", "command_id": key}
                        hit["missing"] = []
            _hints(hit, terms, self.commands, routes)
            results.append((score, hit))
        results.sort(key=lambda item: (-item[0], item[1]["id"]))
        output = {"success": True, "matches": [item[1] for item in results[:limit]], "total": len(results)}
        if not focus and phrase in ("speed", "bake"):
            output["clarify"] = ("Movement, turn, animation playback or simulation speed?" if phrase == "speed"
                                 else "Live draft, source mesh or assembly template?")
        if not results and unspecified_read:
            output["clarify"] = "What do you want to inspect? Name an asset, field, command or runtime state."
        elif not results and focused_route:
            output["hint"] = "The requested capability is unavailable in this mode or registry. Check command_list and refresh=true."
        elif not results:
            output["hint"] = "Try a command id, a field path, fewer words or refresh=true."
        return output


class Discovery:
    """One short-lived snapshot per MCP server. A failed refresh never substitutes stale entries."""

    def __init__(self):
        self._lock = asyncio.Lock()
        self._expires = 0
        self._catalog = None
        self._warnings = []

    async def search(self, listing, invoke, tools, query, target, limit, mode, refresh):
        async with self._lock:
            if refresh or time.monotonic() >= self._expires:
                self._expires = 0
                response = await listing()
                if response.get("success") is not True:
                    return response
                commands = response["commands"]
                ids = {row["id"] for row in commands}
                warnings, sources = [], []
                for name, key in (("Config.Intents", "entries"), ("Recipes.List", "recipes")):
                    rows = []
                    if name in ids:
                        reply = await invoke(name, {}, {"presentation": "silent", "confirm": "reject"})
                        if reply.get("success") and isinstance((reply.get("data") or {}).get(key), list):
                            rows = reply["data"][key]
                        else:
                            warnings.append({"source": name, "code": reply.get("code", "Unavailable")})
                    sources.append(rows)
                self._catalog = Catalog(commands, *sources, await tools())
                self._warnings = warnings
                self._expires = time.monotonic() + (5 if warnings else 60)
            result = self._catalog.search(query, target, limit, mode)
            if self._warnings:
                result["warnings"] = self._warnings
            return result
