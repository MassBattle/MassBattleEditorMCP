"""Offline retrieval checks using the adjacent MassBattle source checkout when available."""

import ast
import json
import re
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock


HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1]))
from massbattle_discovery import Catalog, Discovery


ROOT = HERE.parents[4] / "MassBattle"


def _detail(row, block):
    # Read actual literal arg docs, requirements and flags. Helpers adding arguments
    # indirectly cannot be reconstructed without the live registry.
    args = re.findall(r'(?:\w*Arg\(\w+,|\{)\s*TEXT\("([^"]+)"\),\s*TEXT\("([^"]+)"\),\s*(true|false),'
                      r'\s*TEXT\("[^"]*"\),\s*TEXT\("((?:[^"\\]|\\.)*)"', block)
    row["args"] = [{"name": name, "type": kind, "required": required == "true", "doc": doc}
                   for name, kind, required, doc in args]
    row["panel"] = row["id"].split(".", 1)[0]
    row["destructive"] = ".bDestructive = true" in block
    row["supportsDryRun"] = ".bSupportsDryRun = true" in block
    row["requiresPanelOpen"] = ".bRequiresPanelOpen = true" in block


def _tools():
    # Read the MCP declarations without importing the bridge or starting its transport.
    tree = ast.parse((HERE.parents[1] / "MassBattleMcpServer.py").read_text(encoding="utf-8"))
    for node in tree.body:
        if not isinstance(node, ast.AsyncFunctionDef) or "mcp.tool()" not in map(ast.unparse, node.decorator_list):
            continue
        names = [arg.arg for arg in node.args.args]
        required = names[:len(names) - len(node.args.defaults)]
        schema = {"properties": {name: {} for name in names}, "required": required}
        yield SimpleNamespace(name=node.name, description=ast.get_docstring(node), inputSchema=schema)


def source_catalog(realistic=False):
    # Reconstruct the review's literal descriptors and dynamic command families.
    rows = []
    for path in (ROOT / "Source/MassBattleEditor/Private").rglob("*.cpp"):
        if "Tests" in path.parts or "WeaponForge" in path.name:
            continue
        src = re.sub(r'"\s*\n\s*"', "", path.read_text(encoding="utf-8-sig"))
        for pattern, prefix in (
            (r'\w+\.Id\s*=\s*TEXT\("([^"]+)"\);\s*\w+\.Panel\s*=\s*TEXT\("[^"]+"\);\s*\w+\.Summary\s*=\s*(?:FString\()?TEXT\("((?:[^"\\]|\\.)*)"', ""),
            (r'InitCreatorStepDesc\(\w+, TEXT\("([^"]+)"\), TEXT\("([^"]+)"', ""),
            (r'Make2DDesc\(TEXT\("([^"]+)"\), TEXT\("([^"]+)"', "MeshPrep.Loco2D."),
            (r'MakeOffsetDesc\(TEXT\("([^"]+)"\), TEXT\("([^"]+)"', "MeshPrep.Offset."),
        ):
            for match in re.finditer(pattern, src):
                name, summary = match.groups()
                row = {"id": prefix + name, "summary": summary}
                if realistic:
                    end = src.find(".Register(", match.end())
                    block = src[match.end():end if end >= 0 else match.end()]
                    if "AddBakePlanArgs(" in block:
                        block += src.split("void AddBakePlanArgs(", 1)[1].split("\n\t}", 1)[0]
                    _detail(row, block)
                rows.append(row)
        # Bake.Validate re-registers the Bake.Inspect descriptor with a new ID and summary.
        validate = re.search(r'Desc.Id = TEXT\("Bake.Validate"\);\s*Desc.Summary = TEXT\("([^"]+)"', src)
        if validate:
            inspect = next(row for row in rows if row["id"] == "Bake.Inspect")
            rows.append(dict(inspect, id="Bake.Validate", summary=validate[1]))
        for match in re.finditer(r'Desc.Id = TEXT\("(MoveBench\.(?:Status|Cancel))"\);\s*Desc.Summary = TEXT\("([^"]+)"', src):
            name, summary = match.groups()
            row = {"id": name, "summary": summary}
            if realistic:
                block = src[match.end():src.index(".Register(", match.end())]
                _detail(row, block)
                if name == "MoveBench.Cancel":
                    status = next(item for item in rows if item["id"] == "MoveBench.Status")
                    row["args"] = [dict(arg, required=".bRequired = true" in block) for arg in status["args"]]
            rows.append(row)
    tools = [SimpleNamespace(name=name, description="", inputSchema={})
             for name in re.findall(r'@mcp.tool\(\)\s*async def (\w+)',
                                    (HERE.parents[1] / "MassBattleMcpServer.py").read_text(encoding="utf-8"))]
    intents = json.loads((ROOT / "Config/ConfigIntents.json").read_text(encoding="utf-8-sig"))["entries"]
    recipes = json.loads((ROOT / "Config/SimRecipes.json").read_text(encoding="utf-8-sig"))["recipes"]
    return Catalog(rows, intents, recipes, _tools() if realistic else tools)


class DiscoveryTests(unittest.IsolatedAsyncioTestCase):
    async def test_cached_and_degraded(self):
        listing = AsyncMock(return_value={"success": True, "commands": [
            {"id": "Config.Intents"}, {"id": "Creator.Generate", "requiresPanelOpen": True,
                                      "requiredPanels": ["Creator"], "args": [{"name": "revision", "required": True}]}]})
        invoke = AsyncMock(return_value={"success": False, "code": "Unavailable"})
        tools = AsyncMock(return_value=[])
        discovery = Discovery()
        for refresh in (False, False, True):
            result = await discovery.search(listing, invoke, tools, "Creator.Generate", "", 5, "auto", refresh)
            self.assertTrue(result["warnings"])
            first = result["matches"][0]
            self.assertEqual(first["missing"], ["revision"])
            self.assertEqual(first["requiresPanels"], ["Creator"])
        self.assertEqual(listing.await_count, 2)
        self.assertEqual(invoke.await_count, 2)
        listing.return_value = {"success": False, "code": "NotSent"}
        result = await discovery.search(listing, invoke, tools, "generate", "", 5, "auto", True)
        self.assertFalse(result["success"])

    def test_field_and_fallback(self):
        intent = {"id": "agent.move-speed", "class": "Agent", "steps": [{"path": "Move.XY.MoveSpeed"}]}
        commands = [{"id": "Config.Describe"}, {"id": "Config.Intents"}, {"id": "Config.Get"}]
        def call(query):
            return Catalog(commands, [intent], [], []).search(query)["matches"][0]["call"]
        self.assertEqual(call("Move.XY.MoveSpeed")["args"], {"path": "Move.XY.MoveSpeed", "class": "Agent"})
        self.assertEqual(call("read move speed")["args"], {"paths": ["Move.XY.MoveSpeed"]})
        self.assertEqual(call("increase move speed")["command_id"], "Config.Intents")
        commands.append({"id": "Config.ApplyPatch", "args": [{"name": "asset", "required": True}]})
        self.assertEqual(call("increase move speed")["args"], {"commit": False})

    def test_modes_and_input(self):
        catalog = Catalog([{"id": "Creator.Generate"}, {"id": "Creator.GetRenderBands"}], [], [], [])
        self.assertFalse(catalog.search(" ", limit=1)["success"])
        self.assertFalse(catalog.search("test", limit=50)["success"])
        self.assertFalse(catalog.search("test", mode="anything")["success"])
        self.assertEqual(catalog.search("zzzz")["matches"], [])
        self.assertEqual([r["id"] for r in catalog.search("creator", mode="read")["matches"]],
                         ["Creator.GetRenderBands"])
        self.assertIn("clarify", catalog.search("speed"))
        self.assertIn("clarify", catalog.search("bake"))

    def test_dedicated_tool_effects(self):
        tools = [tool for tool in _tools() if not tool.name.startswith("command_") and tool.name != "recipe_run"]
        previews = {"batch_fx_bake_mesh", "batch_fx_set_renderer_defaults"}
        writes = {
            "unit_export", "unit_write", "unit_create", "unit_delete", "unit_apply_plan",
            "projectile_create", "projectile_write", "projectile_delete",
            "editor_apply_create_vat_unit", "editor_apply_create_vat_unit_from_selection",
            "editor_apply_create_vat_unit_from_actor", "editor_apply_organize_unit_assets",
            "effect_asset_export_text", "effect_asset_soft_delete", "effect_duplicate_asset",
            "effect_discard_unsaved_duplicate",
        }
        writes.update(previews)
        self.assertTrue(writes | {"unit_plan_write", "unit_preview_plan"} <= {tool.name for tool in tools})
        for name in ("future_get_and_apply", "future_preview_plan", "future_operation"):
            tools.append(SimpleNamespace(name=name, description="", inputSchema={}))
            writes.add(name)
        commands = [{"id": key} for key in ("BatchFX.Inspect", "BatchFX.ReadRenderer",
                                           "BatchFX.ConfigureRenderer", "ColliderFX.Bake")]
        catalog = Catalog(commands, [], [], tools)
        for tool in tools:
            name = tool.name
            with self.subTest(name=name):
                first = catalog.search(name, mode="read")["matches"][0]
                self.assertEqual(first["id"], name)
                if name in writes:
                    self.assertEqual(first["effect"], "mayModify")
                    self.assertIn("clarify", first)
                    self.assertNotIn("call", first)
                    write = catalog.search(name, mode="write")["matches"][0]
                    if name in previews:
                        self.assertEqual(write["effect"], "preview")
                        self.assertEqual(write["call"], {"tool": name, "dry_run": True})
                        continue
                    self.assertEqual(write["effect"], "mayModify")
                    self.assertEqual(write["call"], {"tool": name})
                else:
                    self.assertEqual(first["effect"], "read")
                    self.assertEqual(first["call"], {"tool": name})
        result = catalog.search("\u53ea\u67e5\u770b\uff0c\u4e0d\u8981\u4fdd\u5b58")
        self.assertEqual(result["matches"], [])
        self.assertIn("clarify", result)
        for query in ("preview unit_apply_plan", "unit_apply_plan without saving", "unit_write without saving",
                      "\u4e0d\u8981\u4fdd\u5b58 unit_write", "preview unit plan", "read unit diff"):
            with self.subTest(query=query):
                hits = catalog.search(query, limit=10)["matches"]
                self.assertTrue(hits)
                for hit in hits:
                    self.assertNotIn(hit.get("call", {}).get("tool"), writes)

    @unittest.skipUnless((ROOT / "Config/ConfigIntents.json").exists(), "Requires adjacent MassBattle source")
    def test_read_and_change_simulation_and_list_units(self):
        catalog = source_catalog(realistic=True)
        cases = [
            ("\u770b\u770b\u4eff\u771f\u901f\u5ea6", "Sim.Status"), ("read sim speed", "Sim.Status"),
            ("\u5c55\u793a\u4e00\u4e0b\u5f53\u524d\u5b9e\u9645\u8fd0\u884c\u7684\u6a21\u62df\u901f\u5ea6", "Sim.Status"), ("what is the time scale", "Sim.Status"),
            ("set simulation speed", "Debugger.SetSimSpeed"), ("\u8c03\u6574\u4eff\u771f\u901f\u5ea6", "Debugger.SetSimSpeed"),
            ("list all units", "unit_list"), ("list unit configs", "unit_list"), ("\u5217\u51fa\u6240\u6709\u5175\u79cd", "unit_list"),
            ("list active units", "Sim.Entity.List"), ("list all entities", "Sim.Entity.List"),
            ("list available recipes", "Recipes.List"),
        ]
        for query, expected in cases:
            with self.subTest(query=query):
                hits = catalog.search(query)["matches"]
                self.assertTrue(hits)
                self.assertEqual(hits[0]["id"], expected, [hit["id"] for hit in hits])
                call = hits[0]["call"]
                self.assertEqual(call.get("command_id", call["tool"]), expected)
                if expected != "Debugger.SetSimSpeed":
                    self.assertEqual(hits[0]["effect"], "read")
        first = catalog.search("preview set move speed", mode="read")["matches"][0]
        self.assertEqual(first["effect"], "read")
        self.assertNotEqual(first["call"].get("command_id"), "Config.ApplyPatch")

    @unittest.skipUnless((ROOT / "Config/ConfigIntents.json").exists(), "Requires adjacent MassBattle source")
    def test_locomotion_operations(self):
        catalog = source_catalog(realistic=True)
        cases = {
            "MeshPrep.Loco2D.SetSamples": [
                "\u914d\u7f6e\u516b\u65b9\u5411\u79fb\u52a8\u52a8\u753b", "\u914d\u7f6e 2D Locomotion \u6837\u672c", "\u8bbe\u7f6e2D\u79fb\u52a8\u52a8\u753b\u6837\u672c",
                "configure eight-way movement animation", "set 2d locomotion samples",
            ],
            "MeshPrep.Loco.SetKeys": ["\u914d\u7f6e\u4e00\u7ef4\u79fb\u52a8\u52a8\u753b\u6837\u672c", "configure 1D locomotion samples"],
            "MeshPrep.Loco.GetDraft": ["\u67e5\u770b\u79fb\u52a8\u52a8\u753b\u8349\u7a3f", "show the current locomotion draft"],
            "MeshPrep.Loco2D.List": ["\u8bfb\u53d6\u4e8c\u7ef4\u79fb\u52a8\u52a8\u753b\u6837\u672c", "list 2D locomotion samples"],
            "MeshPrep.Loco.List": ["list locomotion variants", "list 1d locomotion samples"],
            "MeshPrep.Loco.AddItem": ["\u65b0\u589e\u4e00\u4e2a\u79fb\u52a8\u52a8\u753b\u53d8\u4f53", "add another locomotion variant",
                                      "create a movement animation variant"],
        }
        for expected, queries in cases.items():
            for query in queries:
                with self.subTest(query=query):
                    hits = catalog.search(query, limit=10)["matches"]
                    ids = [hit["id"] for hit in hits]
                    self.assertEqual(ids[:1], [expected], ids)
                    if expected != "MeshPrep.Loco.AddItem":
                        self.assertNotIn("MeshPrep.Loco.AddItem", ids)
                    call = hits[0]["call"]
                    self.assertEqual(call["command_id"], expected)
                    self.assertEqual(call.get("args", {}), {})
                    if expected.endswith((".GetDraft", ".List")):
                        self.assertEqual(hits[0]["effect"], "read")
                    elif hits[0]["supportsDryRun"]:
                        self.assertIs(call["flags"]["dryRun"], True)
        for name in ("MeshPrep.Loco.AddItem", "MeshPrep.Loco2D.SetSamples"):
            result = catalog.search(name, mode="read")["matches"][0]
            self.assertEqual(result["call"], {"tool": "command_describe", "command_id": name})

    @unittest.skipUnless((ROOT / "Config/ConfigIntents.json").exists(), "Requires adjacent MassBattle source")
    def test_paraphrases(self):
        catalog = source_catalog(realistic=True)
        self.assertTrue(catalog.commands["Config.Get"]["args"])
        suite = json.loads((HERE.parent / "agent_paraphrases.json").read_text(encoding="utf-8"))
        for query, target, expected, action in suite:
            with self.subTest(query=query):
                hits = catalog.search(query, target)["matches"]
                self.assertTrue(hits)
                first = hits[0]
                self.assertEqual(first["id"], expected, [hit["id"] for hit in hits])
                call = first["call"]
                self.assertEqual(call.get("command_id", call["tool"]), action)
                if action == "Config.ApplyPatch":
                    self.assertIs(call["args"]["commit"], False)
                    self.assertIn("asset", first["missing"])
                    self.assertIn("edits", first["missing"])
                elif action == "recipe_run":
                    self.assertIs(call["execute"], False)
                else:
                    self.assertEqual(first["effect"], "read")
                    if action == "Config.Get":
                        self.assertIn("asset", first["missing"])
                        self.assertTrue(call["args"]["paths"])

    def test_registry_routes_and_call_templates(self):
        def row(key, *names, preview=False):
            return {"id": key, "supportsDryRun": preview,
                    "args": [{"name": n, "required": n in {"asset", "system", "shape"}} for n in names]}

        commands = [row("Bake.Inspect", "asset", "requireCloth", "requireQuery", "requireRagdoll", "details", "crc"),
                    row("Bake.Validate", "asset", "requireQuery", "requireRagdoll"),
                    row("Creator.BakeComposite", preview=True), row("Creator.BakeStandard", "attPath", preview=True),
                    row("MeshPrep.PatchAnimSets", "asset", "edits", preview=True),
                    row("BatchFX.Inspect", "system", "purpose"), row("Spatial.Query", "shape", "bones"),
                    row("Sim.BodyPoses"), row("MoveBench.Run", preview=True), row("MoveBench.Status"),
                    row("Blueprint.DescribeTraceNode", "node", "target", "shape"),
                    row("Debugger.Capture", "action", "agent", "id"),
                    row("MoveBench.Cancel"), row("Debugger.GetState")]
        catalog = Catalog(commands, [], [], _tools())

        def first(query, key):
            hit = catalog.search(query)["matches"][0]
            self.assertEqual(hit["id"], key, query)
            return hit

        cape = first("给角色烘焙披风并确认碰撞", "Creator.BakeComposite")
        self.assertEqual(cape["call"]["flags"], {"dryRun": True})
        self.assertEqual(cape["followUp"]["call"]["command_id"], "Bake.Inspect")
        self.assertEqual(cape["followUp"]["call"]["args"], {"requireCloth": True})
        self.assertEqual(first("检查这个合批 Mesh 能否挂载", "BatchFX.Inspect")["call"]["args"],
                         {"purpose": "meshAttachments"})
        self.assertEqual(first("inspect batch FX template", "BatchFX.Inspect")["call"]["args"],
                         {"purpose": "colliderBakeTemplate"})
        self.assertEqual(first("inspect baked XYZ texture CRC", "Bake.Inspect")["call"]["args"], {"crc": True})
        self.assertEqual(first("validate ragdoll product", "Bake.Validate")["call"]["args"], {"requireRagdoll": True})
        self.assertEqual(first("validate bone query product", "Bake.Validate")["call"]["args"], {"requireQuery": True})
        self.assertEqual(first("查询披风绑定", "Bake.Inspect")["call"]["args"], {"requireCloth": True})
        self.assertIn("attPath", first("预检已有 ATT 烘焙", "Creator.BakeStandard")["missing"])
        self.assertTrue(first("只加三段攻击片段", "MeshPrep.PatchAnimSets")["call"]["flags"]["dryRun"])
        for query in ("骨骼检测", "命中哪根骨骼", "Bone Trace"):
            trace = first(query, "Spatial.Query")
            self.assertEqual(trace["call"]["args"], {"bones": True})
            self.assertEqual(set(trace["missing"]), {"shape", "agent", "boneShape"})
            self.assertIn("Sim.BodyPoses", [h["id"] for h in catalog.search(query)["matches"]])
        first("读取骨骼姿态", "Sim.BodyPoses")
        for query in ("重同步状态", "查询网络恢复进度", "网络恢复状态", "查看联网恢复进度", "查看网络重连状态",
                      "network recovery progress", "net recovery status", "network resync"):
            self.assertEqual(first(query, "Debugger.GetState")["effect"], "read")
        for query in ("查询任务进度", "job progress", "operation status"):
            self.assertEqual(first(query, "operation_status")["missing"], ["request_id"])
        first("压测任务进度", "MoveBench.Status")
        for query, node, shape in (("蓝图实体检测节点盒体扫掠引脚", "TraceEntity", "BoxSweep"),
                                   ("TraceAgentBones CapsuleSweep pins", "TraceAgentBones", "CapsuleSweep")):
            trace_node = first(query, "Blueprint.DescribeTraceNode")
            self.assertEqual(trace_node["effect"], "read")
            self.assertEqual(trace_node["call"]["args"], {"node": node, "shape": shape, "target": "Agent"})
            self.assertFalse(trace_node["missing"])
        for query in ("调试器捕获状态", "debugger capture status", "Debugger.Capture"):
            capture = first(query, "Debugger.Capture")
            self.assertEqual(capture["effect"], "read")
            self.assertEqual(capture["call"]["args"], {"action": "status"})
            self.assertIn("id", capture["missing"])
        for query in ("开始捕获角色", "start debugger capture"):
            start = first(query, "Debugger.Capture")
            self.assertEqual(start["effect"], "read")
            self.assertEqual(start["call"]["tool"], "command_describe")
            self.assertIn("agent", start["hint"])
        for query in ("性能", "压测", "MoveBench", "PBD", "Physics", "PIE"):
            self.assertTrue(first(query, "MoveBench.Run")["call"]["flags"]["dryRun"])
        self.assertEqual(first("压测进度", "MoveBench.Status")["effect"], "read")
        self.assertEqual(first("取消压测", "MoveBench.Cancel")["call"]["tool"], "command_describe")
        for query in ("给角色烘焙披风并确认碰撞", "MoveBench.Run", "MeshPrep.PatchAnimSets"):
            for hit in catalog.search(query, mode="read")["matches"]:
                self.assertNotEqual(hit["effect"], "mayModify")

        limited = Catalog([row("BatchFX.Inspect", "system"), row("Creator.BakeComposite")], [], [], _tools())
        fx = limited.search("检查这个合批 Mesh 能否挂载")["matches"][0]
        self.assertEqual(fx["call"]["args"], {})
        self.assertIn("meshAttachments", fx["hint"])
        first_bake = limited.search("给角色烘焙披风并确认碰撞")["matches"][0]
        self.assertEqual(first_bake["call"]["tool"], "command_describe")
        self.assertNotIn("followUp", first_bake)
        legacy = Catalog([row("Spatial.Query", "shape"), row("Sim.Status")], [], [], _tools())
        for query in ("Bone Trace", "MoveBench", "压测进度", "重同步状态", "查询网络恢复进度"):
            self.assertEqual(legacy.search(query)["matches"], [], query)
            self.assertIn("hint", legacy.search(query))
        absent = Catalog([], [], [], _tools())
        for hit in absent.search("batch mesh attachment")["matches"]:
            self.assertNotIn("command_id", hit.get("call", {}))
            self.assertNotEqual(hit["id"], "batch_fx_inspect")

    @unittest.skipUnless((ROOT / "Config/ConfigIntents.json").exists(), "Requires adjacent MassBattle source")
    def test_source_bake_routes(self):
        catalog = source_catalog(realistic=True)
        for query, key in (("给角色烘焙披风并确认碰撞", "Creator.BakeComposite"),
                           ("bake prepared ATT", "Creator.BakeStandard"),
                           ("添加攻击片段", "MeshPrep.PatchAnimSets"),
                           ("回读披风绑定", "Bake.Inspect"),
                           ("检查这个合批 Mesh 能否挂载", "BatchFX.Inspect"),
                           ("重同步状态", "Debugger.GetState"),
                           ("查询网络恢复进度", "Debugger.GetState"),
                           ("validate bone query product", "Bake.Validate"),
                           ("读取骨骼姿态", "Sim.BodyPoses"),
                           ("PIE 性能压测", "MoveBench.Run"),
                           ("MoveBench progress", "MoveBench.Status"),
                           ("取消压测", "MoveBench.Cancel"),
                           ("命中哪根骨骼", "Spatial.Query")):
            with self.subTest(query=query):
                first = catalog.search(query)["matches"][0]
                self.assertEqual(first["id"], key)
                call = first["call"]
                self.assertEqual(call["command_id"], key)
                if key == "MoveBench.Cancel":
                    self.assertEqual(call["tool"], "command_describe")
                if key == "Sim.BodyPoses":
                    self.assertIn("agent", first["missing"])
                if key == "MoveBench.Run" or key.startswith(("Creator.", "MeshPrep.")):
                    self.assertEqual(call["flags"], {"dryRun": True})
                if key == "Spatial.Query":
                    self.assertTrue(call["args"]["bones"])
                if key == "Bake.Validate":
                    self.assertTrue(call["args"]["requireQuery"])
                if key == "Creator.BakeComposite":
                    self.assertTrue(first["followUp"]["call"]["args"]["requireCloth"])
                if key == "BatchFX.Inspect" and any(a["name"] == "purpose" for a in catalog.commands[key]["args"]):
                    self.assertEqual(call["args"]["purpose"], "meshAttachments")

    def test_context_is_not_a_subject(self):
        tools = [SimpleNamespace(name="unit_get", description="Read one unit config.",
                                 inputSchema={"properties": {"unit_path": {}}, "required": ["unit_path"]})]
        catalog = Catalog([{"id": "Creator.Generate", "destructive": True},
                           {"id": "MeshPrep.Preview.SetSpeed", "supportsDryRun": True}], [], [], tools)
        self.assertFalse(catalog.search("unit violin", target="AgentConfig")["matches"])
        self.assertFalse(catalog.search("Creator tablecloth")["matches"])
        result = catalog.search("MeshPrep.Preview.SetSpeed")["matches"][0]
        self.assertEqual(result["id"], "MeshPrep.Preview.SetSpeed")
        self.assertEqual(result["call"]["tool"], "command_describe")
        result = catalog.search("what does Creator.Generate do?")["matches"][0]
        self.assertEqual(result["call"]["tool"], "command_describe")
        result = catalog.search("unit_get")["matches"][0]
        self.assertEqual(result["missing"], ["unit_path"])

    @unittest.skipUnless((ROOT / "Config/ConfigIntents.json").exists(), "Requires adjacent MassBattle source")
    def test_source_ranking(self):
        catalog = source_catalog()
        self.assertGreaterEqual(len(catalog.commands), 220)
        cases = json.loads((HERE.parent / "agent_queries.json").read_text(encoding="utf-8"))
        self.assertGreaterEqual(len(cases), 60)
        top1, top3 = [], []
        for query, expected in cases:
            ids = [hit["id"] for hit in catalog.search(query)["matches"]]
            if expected not in ids[:1]:
                top1.append((query, expected, ids[:3]))
            if expected not in ids[:3]:
                top3.append((query, expected, ids[:3]))
        self.assertLessEqual(len(top3), len(cases) * 0.02, (top3, top1))
        self.assertLessEqual(len(top1), len(cases) * 0.10, top1)
        for query, expected in cases[:4]:
            self.assertEqual(catalog.search(query)["matches"][0]["id"], expected)
