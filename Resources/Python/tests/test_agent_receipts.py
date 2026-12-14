"""Exercise the public command and receipt API without an Unreal process."""

import json
import sys
import unittest
from pathlib import Path
from unittest.mock import AsyncMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import MassBattleMcpServer as server


class ReceiptTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.connection = AsyncMock()
        patcher = patch.object(server, "get_connection", return_value=self.connection)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.send = self.connection.send_command

    async def test_schema_and_synchronous_wire_compatibility(self):
        schemas = {tool.name: tool.inputSchema for tool in await server.mcp.list_tools()}
        schema = schemas["command_invoke"]
        self.assertEqual(schema["required"], ["command_id"])
        self.assertIs(schema["properties"]["background"]["default"], False)
        self.assertEqual(schemas["operation_status"]["required"], ["request_id"])
        self.send.return_value = {"success": True, "code": "Ok", "outputs": ["original"]}
        result = await server.command_invoke("Creator.BakeStandard", {}, {"dryRun": True}, "sync")
        self.assertEqual(result["outputs"], ["original"])
        command, params = self.send.await_args.args
        self.assertEqual(command, "MCP_CommandInvoke")
        self.assertEqual(params["RequestId"], "sync")
        self.assertNotIn("Background", params)
        self.assertTrue(json.loads(params["FlagsJson"])["dryRun"])

    async def test_pending_progress_and_partial_failure_never_repeat_a_write(self):
        for key in ("Creator.BakeStandard", "Creator.BakeComposite"):
            self.send.reset_mock()
            status = {"success": True, "code": "Pending", "stage": "SavePackages",
                      "updatedAt": "2026-01-01T12:00:00Z", "savedPackages": ["/Game/Test/Mesh"],
                      "savedPackagesTruncated": True}
            failure = {"success": False, "code": "Creator.SavePackagesFailed", "data": {"assets": [{"saved": True}]}}
            self.send.side_effect = [
                {"success": True, "code": "Pending", "stage": "Queued"},
                status, {"success": True, "code": "Finished", "result": failure},
            ]
            args = {"revision": "abc"}
            pending = await server.command_invoke(key, args, request_id="bake", background=True)
            self.assertEqual(pending["code"], "Pending")
            self.assertEqual(pending["requestId"], "bake")
            command, params = self.send.await_args.args
            self.assertEqual(command, "MCP_CommandInvoke")
            self.assertEqual(params["CommandId"], key)
            self.assertIs(params["Background"], True)
            self.assertEqual(params["RequestId"], "bake")
            self.assertEqual(json.loads(params["ArgsJson"]), args)
            self.assertNotIn("Background", json.loads(params["FlagsJson"]))
            running = await server.operation_status(pending["requestId"])
            self.assertEqual(running["savedPackages"], ["/Game/Test/Mesh"])
            self.assertTrue(running["savedPackagesTruncated"])
            self.assertEqual(running["stage"], "SavePackages")
            self.assertIn("updatedAt", running)
            finished = await server.operation_status("bake")
            self.assertTrue(finished["success"])
            self.assertFalse(finished["result"]["success"])
            self.assertEqual(finished["result"], failure)
            self.assertEqual(self.send.await_count, 3)
            for call in self.send.await_args_list[1:]:
                self.assertEqual(call.args, ("MCP_OperationStatus", {"RequestId": "bake"}))

    async def test_invalid_requests_never_reach_the_bridge(self):
        for key, value in (("Creator.Generate", True), ("Creator.BakeStandard", "false")):
            result = await server.command_invoke(key, background=value)
            self.assertEqual(result["code"], "InvalidArgs")
        for request_id in (" ", "x" * 129):
            self.assertEqual((await server.operation_status(request_id))["code"], "InvalidArgs")
            result = await server.command_invoke("Creator.BakeComposite", request_id=request_id, background=True)
            self.assertEqual(result["code"], "InvalidArgs")
        self.send.assert_not_awaited()

    async def test_unknown_duplicate_and_omitted_results_are_not_replayed(self):
        self.send.side_effect = [{"success": False, "code": "OutcomeUnknown"},
                                 {"success": False, "code": "OutcomeUnknown"},
                                 {"success": False, "code": "DuplicateRequest"},
                                 {"success": True, "code": "Finished", "resultOmitted": True}]
        lost = await server.command_invoke("Creator.BakeStandard", background=True)
        self.assertTrue(lost["requestId"])
        self.assertFalse(lost["safeToRetry"])
        missing = await server.operation_status(lost["requestId"])
        self.assertFalse(missing["safeToRetry"])
        self.assertIn("Do not resubmit", missing["recovery"])
        duplicate = await server.command_invoke("Creator.BakeComposite", request_id="duplicate", background=True)
        self.assertEqual(duplicate["code"], "DuplicateRequest")
        self.assertTrue((await server.operation_status("duplicate"))["resultOmitted"])
        self.assertEqual(self.send.await_count, 4)
