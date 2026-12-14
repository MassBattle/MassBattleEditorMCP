"""Exercise recipe execution with a mock editor only."""

import asyncio
import json
import sys
import unittest
from pathlib import Path


HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1]))
from massbattle_workflows import REVIEWED, run_recipe


RECIPES = HERE.parents[4] / "MassBattle/Config/SimRecipes.json"
WORLD = "/Game/Example.Example"
SESSION = "session.pause_step_resume"


class FakeEditor:
    def __init__(self):
        self.commands = []
        self.world = WORLD
        self.pending = 0
        self.tick = 5
        self.paused = False
        self.recipes = {SESSION: {
            "id": SESSION, "params": [],
            "steps": [{"command": "Sim.SetPaused", "args": {"paused": True}},
                      {"command": "Sim.Status", "args": {}, "expect": [{"path": "userPaused", "equals": True}]},
                      {"command": "Sim.Step", "args": {"ticks": 2}},
                      {"command": "Sim.SetPaused", "args": {"paused": False}}],
        }}

    async def invoke(self, command, args, flags, request_id):
        self.commands.append((command, args, flags, request_id))
        data = {}
        if command == "Recipes.List":
            data = {"recipes": [self.recipes[args["id"]]]}
        elif command == "Recipes.Validate":
            data = {"valid": True}
        elif command == "Sim.SetPaused":
            self.paused = args["paused"]
        elif command == "Sim.Status":
            if self.pending:
                self.pending -= 1
                self.paused = self.pending == 0
            data = {"valid": True, "worldPath": self.world, "stepPending": bool(self.pending),
                    "tick": self.tick, "userPaused": self.paused}
        elif command == "Sim.Step":
            self.pending = 2
            self.tick += args["ticks"]
            data = {"targetTick": self.tick, "worldPath": self.world}
        elif command == "Spawn.Batch":
            data = {"handles": ["1:4", "2:3"]}
        elif command in ("Sim.Entity.List", "Spatial.Query", "Damage.Apply"):
            data = {"count": 4}
        elif command == "Sim.Entity.Get":
            data = {"values": [{"handle": key, "path": field, "value": 0 if field == "Team.index" else 90}
                               for key in args["handles"] for field in args["paths"]]}
        elif command == "Debuff.List":
            data = {"rows": [{"slows": [{"strength": 0.5}]}]}
        elif command in ("Anim.Get", "Anim.GetAim"):
            data = {"rows": [{"hasClip": True, "hasTarget": True, "elapsed": 1.5}]}
        elif command.startswith("Anim."):
            data = {"refused": []}
        return {"success": True, "ok": True, "code": "Ok", "data": data}


class WorkflowTests(unittest.IsolatedAsyncioTestCase):
    async def test_preview_never_resolves_world(self):
        editor = FakeEditor()
        result = await run_recipe(editor.invoke, SESSION, {}, "", False, 1)
        self.assertEqual(result["code"], "Preview")
        self.assertEqual([item[0] for item in editor.commands], ["Recipes.List", "Recipes.Validate"])

    async def test_step_waits_then_resumes(self):
        editor = FakeEditor()
        result = await run_recipe(editor.invoke, SESSION, {}, WORLD, True, 2)
        self.assertTrue(result["success"], result)
        self.assertEqual(result["steps"][2]["completedTick"], 7)
        self.assertEqual([call[0] for call in editor.commands[-3:]], ["Sim.Status", "Sim.Status", "Sim.SetPaused"])
        self.assertFalse(editor.paused)
        self.assertTrue(all(call[1].get("worldPath") == WORLD for call in editor.commands[2:]))
        self.assertTrue(all(call[2] == {"presentation": "silent", "confirm": "reject"} for call in editor.commands))
        self.assertEqual(len(set(call[3] for call in editor.commands)), result["calls"])

    async def test_world_loss_stops_before_resume(self):
        editor = FakeEditor()

        async def change_world(*args):
            if editor.pending:
                editor.world = "WorldB"
            return await editor.invoke(*args)

        result = await run_recipe(change_world, SESSION, {}, "", True, 2)
        self.assertEqual(result["code"], "WorldChanged")
        self.assertEqual(result["failedStep"], 2)
        self.assertEqual(len(result["effects"]), 2)
        self.assertEqual(editor.commands[-1][0], "Sim.Status")

    async def test_stop_on_failed_expectation(self):
        editor = FakeEditor()
        editor.recipes[SESSION]["steps"][1]["expect"][0]["equals"] = False
        result = await run_recipe(editor.invoke, SESSION, {}, "", True, 1)
        self.assertEqual(result["code"], "ExpectationFailed")
        self.assertNotIn("Sim.Step", [row[0] for row in editor.commands])

    async def test_timeout_never_replays(self):
        editor = FakeEditor()

        async def timeout(*args):
            result = await editor.invoke(*args)
            if args[0] == "Sim.Step":
                raise asyncio.TimeoutError()
            return result

        result = await run_recipe(timeout, SESSION, {}, "", True, 2)
        self.assertEqual(result["code"], "OutcomeUnknown")
        self.assertEqual(result["requestId"], editor.commands[-1][-1])
        self.assertEqual([row[0] for row in editor.commands].count("Sim.Step"), 1)

    async def test_preflight_rejects_unknown_params_and_untrusted_sequences(self):
        editor = FakeEditor()
        result = await run_recipe(editor.invoke, SESSION, {"typo": 1}, "", True, 1)
        self.assertEqual(result["code"], "InvalidArgs")
        editor.recipes[SESSION]["steps"][-1]["command"] = "Creator.Generate"
        result = await run_recipe(editor.invoke, SESSION, {}, "", True, 1)
        self.assertEqual(result["code"], "UnreviewedRecipe")
        self.assertEqual([c[0] for c in editor.commands], ["Recipes.List", "Recipes.List"])

    @unittest.skipUnless(RECIPES.exists(), "Requires adjacent MassBattle recipes")
    async def test_every_reviewed_recipe(self):
        editor = FakeEditor()
        editor.recipes = {row["id"]: row for row in json.loads(RECIPES.read_text(encoding="utf-8-sig"))["recipes"]}
        for recipe in REVIEWED:
            with self.subTest(recipe=recipe):
                params = {"handles": ["3:8"]} if recipe == "damage.point_by_handle" else {}
                result = await run_recipe(editor.invoke, recipe, params, WORLD, True, 2)
                self.assertTrue(result["success"], result)

    @unittest.skipUnless(RECIPES.exists(), "Requires adjacent MassBattle recipes")
    async def test_empty_handles_and_wrong_type_are_rejected(self):
        editor = FakeEditor()
        editor.recipes = {row["id"]: row for row in json.loads(RECIPES.read_text(encoding="utf-8-sig"))["recipes"]}
        result = await run_recipe(editor.invoke, "damage.point_by_handle", {"handles": "2:3"}, "", True, 1)
        self.assertEqual(result["code"], "InvalidArgs")

        async def no_handles(*args):
            result = await editor.invoke(*args)
            if args[0] == "Spawn.Batch":
                result["data"] = {"queued": 1}
            return result

        result = await run_recipe(no_handles, "entity.inspect_agent", {}, WORLD, True, 2)
        self.assertEqual(result["code"], "BadBinding")
        self.assertEqual(editor.commands[-1][0], "Spawn.Batch")
