"""Check wire compatibility without connecting to Unreal."""

import json
import sys
import unittest
from pathlib import Path
from unittest.mock import AsyncMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import MassBattleMcpServer as server


class BatchFxPurposeTests(unittest.IsolatedAsyncioTestCase):
    async def test_purpose_is_optional_and_keeps_request_id_position(self):
        tools = {tool.name: tool.inputSchema for tool in await server.mcp.list_tools()}
        self.assertIn("purpose", tools["batch_fx_inspect"]["properties"])
        self.assertEqual(tools["batch_fx_inspect"]["required"], ["system"])
        with patch.object(server, "get_connection") as connection:
            send = connection.return_value.send_command = AsyncMock()
            for purpose in ("", "meshAttachments", "colliderBakeTemplate"):
                send.return_value = {"success": True, "data": {"compiling": True}}
                result = await server.batch_fx_inspect("/Game/FX/Example", "inspect-1", purpose)
                command, params = send.await_args.args
                self.assertEqual(command, "MCP_CommandInvoke")
                self.assertEqual(params["CommandId"], "BatchFX.Inspect")
                self.assertEqual(params["RequestId"], "inspect-1")
                expected = {"system": "/Game/FX/Example"}
                if purpose:
                    expected["purpose"] = purpose
                self.assertEqual(json.loads(params["ArgsJson"]), expected)
                self.assertTrue(result["data"]["compiling"])
