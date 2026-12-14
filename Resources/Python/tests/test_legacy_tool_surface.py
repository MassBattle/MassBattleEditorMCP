import json
import sys
import unittest
from pathlib import Path
from unittest.mock import AsyncMock, patch


PYTHON_DIR = Path(__file__).resolve().parents[1]
if str(PYTHON_DIR) not in sys.path:
    sys.path.insert(0, str(PYTHON_DIR))

import MassBattleMcpServer as server


class BatchFxToolTests(unittest.IsolatedAsyncioTestCase):
    async def test_live_tool_schema(self):
        tools = {tool.name: tool.inputSchema for tool in await server.mcp.list_tools()}
        self.assertFalse(any(name.startswith("niagara_") for name in tools))
        self.assertEqual({name for name in tools if name.startswith("batch_fx_")}, {
            "batch_fx_get_api_status", "batch_fx_inspect", "batch_fx_read_renderer_defaults",
            "batch_fx_set_renderer_defaults", "batch_fx_bake_mesh",
        })
        self.assertTrue({"effect_asset_query", "effect_asset_read_summary",
                         "effect_duplicate_asset", "effect_discard_unsaved_duplicate"} <= tools.keys())
        for name in ("batch_fx_set_renderer_defaults", "batch_fx_bake_mesh"):
            self.assertIs(tools[name]["properties"]["dry_run"]["default"], True)
        self.assertEqual(tools["batch_fx_set_renderer_defaults"]["required"], ["target_class_path"])
        self.assertEqual(tools["batch_fx_bake_mesh"]["required"], ["output", "mesh"])

    async def test_live_status_and_read_routes(self):
        with patch.object(server, "get_connection") as connection:
            send = connection.return_value.send_command = AsyncMock(return_value={"success": True})
            await server.batch_fx_get_api_status()
            send.assert_awaited_once_with("MCP_BatchFxGetApiStatus")
            for fn, name, field in (
                (server.batch_fx_inspect, "BatchFX.Inspect", "system"),
                (server.batch_fx_read_renderer_defaults, "BatchFX.ReadRenderer", "renderer"),
            ):
                await fn("/Game/FX/Asset", request_id="read-" + field)
                command, params = send.await_args.args
                self.assertEqual(command, "MCP_CommandInvoke")
                self.assertEqual(params["CommandId"], name)
                self.assertEqual(params["RequestId"], "read-" + field)
                self.assertEqual(json.loads(params["ArgsJson"]), {field: "/Game/FX/Asset"})

    async def test_renderer_patch_preserves_omissions_zero_false_and_receipt(self):
        with patch.object(server, "get_connection") as connection:
            send = connection.return_value.send_command = AsyncMock(
                return_value={"success": True, "data": {"saved": False}})
            result = await server.batch_fx_set_renderer_defaults(
                "/Game/BP_FX.BP_FX_C", subtype=0, pooling_cooldown=0.0,
                mesh_attachments=False, save_assets=False, request_id="preview")
            command, params = send.await_args.args
            self.assertEqual(command, "MCP_CommandInvoke")
            self.assertEqual(params["CommandId"], "BatchFX.ConfigureRenderer")
            self.assertEqual(json.loads(params["ArgsJson"]), {
                "renderer": "/Game/BP_FX.BP_FX_C", "subtype": 0, "poolingCooldown": 0.0,
                "meshAttachments": False, "save": False,
            })
            self.assertTrue(json.loads(params["FlagsJson"])["dryRun"])
            self.assertEqual(result["requestId"], "preview")
            self.assertFalse(result["data"]["saved"])

    async def test_renderer_positional_arguments_and_explicit_apply(self):
        with patch.object(server, "get_connection") as connection:
            send = connection.return_value.send_command = AsyncMock(return_value={"success": True})
            await server.batch_fx_set_renderer_defaults(
                "/Game/BP", "/Game/NS", "/Game/NDC", 2, 1024, 2.5, False,
                dry_run=False, presentation="silent", request_id="apply")
            params = send.await_args.args[1]
            self.assertEqual(json.loads(params["ArgsJson"]), {
                "renderer": "/Game/BP", "system": "/Game/NS", "ndc": "/Game/NDC",
                "subtype": 2, "batchSize": 1024, "poolingCooldown": 2.5, "save": False,
            })
            self.assertEqual(json.loads(params["FlagsJson"]), {
                "dryRun": False, "confirm": "auto", "presentation": "silent",
            })

    async def test_mesh_bake_previews_and_propagates_authorization(self):
        with patch.object(server, "get_connection") as connection:
            send = connection.return_value.send_command = AsyncMock(return_value={"success": True})
            await server.batch_fx_bake_mesh("/Game/New", "/Game/Mesh")
            command, params = send.await_args.args
            self.assertEqual(command, "MCP_CommandInvoke")
            self.assertEqual(params["CommandId"], "ColliderFX.Bake")
            self.assertEqual(json.loads(params["ArgsJson"]), {"output": "/Game/New", "mesh": "/Game/Mesh"})
            self.assertTrue(json.loads(params["FlagsJson"])["dryRun"])
            send.return_value = {"success": False, "code": "NeedsConfirmation"}
            result = await server.batch_fx_bake_mesh(
                "/Game/New", "/Game/Mesh", "/Game/Mat", "/Game/Template",
                dry_run=False, confirm="reject", request_id="rejected")
            params = send.await_args.args[1]
            self.assertFalse(result["success"])
            self.assertEqual(result["code"], "NeedsConfirmation")
            self.assertEqual(result["requestId"], "rejected")
            self.assertEqual(json.loads(params["FlagsJson"])["confirm"], "reject")
            self.assertEqual(json.loads(params["ArgsJson"])["template"], "/Game/Template")
            self.assertEqual(json.loads(params["ArgsJson"])["material"], "/Game/Mat")

    async def test_invalid_policy_never_reaches_editor(self):
        with patch.object(server, "get_connection") as connection:
            result = await server.batch_fx_bake_mesh("/Game/New", "/Game/Mesh", dry_run=None)
            self.assertEqual(result["code"], "InvalidArgs")
            result = await server.batch_fx_set_renderer_defaults("/Game/BP", confirm="bad", subtype=1)
            self.assertEqual(result["code"], "InvalidArgs")
            result = await server.batch_fx_set_renderer_defaults("/Game/BP", dry_run=False)
            self.assertEqual(result["code"], "InvalidArgs")
            result = await server.batch_fx_set_renderer_defaults("/Game/BP", dry_run=False, subtype=1, save_assets=None)
            self.assertEqual(result["code"], "InvalidArgs")
            connection.assert_not_called()
