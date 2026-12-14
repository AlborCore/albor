import json
import os
import struct
import unittest
import zlib
from pathlib import Path

from albor_automation import McpClient, McpError, TestSession, expect, launch
from albor_automation.transport import default_transport

# the caller's executable wins, with this repository's built fixture for plain discovery
_REFERENCE_APP = Path(os.environ.get("ALBOR_TEST_APPLICATION") or Path(__file__).resolve().parents[2] / ".build-debug" / "tests" / "albor-automation-reference-app")
if os.name == "nt":
    _REFERENCE_APP = _REFERENCE_APP.with_suffix(".exe")

# the tool names the standard host permits (§10.3)
_STANDARD_TOOLS = {"semantic.tree", "semantic.find", "semantic.value", "semantic.bounds", "semantic.read", "semantic.invoke", "semantic.actions", "semantic.set_value", "semantic.set_focused", "input.type", "input.click", "input.pointer", "input.key", "input.wheel", "command.list", "command.get", "command.invoke", "command.can_undo", "command.undo", "command.redo", "capture.screenshot"}

# the value the form slider starts at
_INITIAL_LEVEL = 0.5

# the signature every png the host captures carries
_PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"

# the cast margin a headless popup reserves, which the card sits inside (§5.2)
_POPUP_INSET = 24


def _decode_png(data: bytes) -> tuple[int, int, bytes]:
    # the header is checked first, because a decoder must not read another container as a png (ISO 15948)
    if not data.startswith(_PNG_SIGNATURE):
        raise AssertionError("the capture is not a png")
    offset = len(_PNG_SIGNATURE)
    width = 0
    height = 0
    compressed = bytearray()
    while offset < len(data):
        length = struct.unpack(">I", data[offset : offset + 4])[0]
        kind = data[offset + 4 : offset + 8]
        payload = data[offset + 8 : offset + 8 + length]
        offset += 12 + length
        if kind == b"IHDR":
            width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", payload)
            if depth != 8 or colour != 6 or interlace != 0:
                raise AssertionError("the capture is not an 8 bit rgba png")
        elif kind == b"IDAT":
            compressed += payload
        elif kind == b"IEND":
            break
    raw = zlib.decompress(bytes(compressed))
    stride = width * 4
    pixels = bytearray(width * height * 4)
    previous = bytearray(stride)
    position = 0
    for row in range(height):
        filter_type = raw[position]
        position += 1
        line = bytearray(raw[position : position + stride])
        position += stride
        for index in range(stride):
            left = line[index - 4] if index >= 4 else 0
            above = previous[index]
            upper_left = previous[index - 4] if index >= 4 else 0
            if filter_type == 1:
                line[index] = (line[index] + left) & 0xFF
            elif filter_type == 2:
                line[index] = (line[index] + above) & 0xFF
            elif filter_type == 3:
                line[index] = (line[index] + (left + above) // 2) & 0xFF
            elif filter_type == 4:
                estimate = left + above - upper_left
                distances = (abs(estimate - left), abs(estimate - above), abs(estimate - upper_left))
                predictor = (left, above, upper_left)[distances.index(min(distances))]
                line[index] = (line[index] + predictor) & 0xFF
        pixels[row * stride : (row + 1) * stride] = line
        previous = line
    return width, height, bytes(pixels)


class AutomationCompatibilityChecks(unittest.TestCase):

    def test_discovery_and_handshake_reach_the_host(self) -> None:
        # arrange: launch the fixture application in an isolated session
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            # assert: the host published a descriptor with the mcp protocol
            descriptor = json.loads(app.descriptor_path().read_text())
            self.assertEqual(descriptor["protocol"], "mcp")
            self.assertEqual(descriptor["protocolVersion"], "2024-11-05")
            self.assertTrue(Path(descriptor["token"]).is_file())
            # assert: the client completed the handshake with that token
            self.assertEqual(app.client().server_info()["name"], "albor")

    def test_wrong_and_missing_tokens_are_refused(self) -> None:
        # arrange: launch without a client so the one host connection is free
        with TestSession(launch(str(_REFERENCE_APP), connect=False), self.id()) as app:
            descriptor = json.loads(app.descriptor_path().read_text())
            endpoint = descriptor["socket"]
            self.assertTrue(Path(descriptor["token"]).is_file())
            # act
            wrong = McpClient(endpoint, "not-the-session-token")
            try:
                with self.assertRaises(McpError) as context:
                    wrong.connect()
                self.assertIn("authentication failed", str(context.exception))
            finally:
                wrong.close()
            # act
            missing = McpClient(endpoint, None)
            try:
                with self.assertRaises(McpError) as context:
                    missing.connect()
                self.assertIn("authentication failed", str(context.exception))
            finally:
                missing.close()

    def test_a_request_before_handshake_is_refused(self) -> None:
        # arrange: launch without a client and open the transport directly
        with TestSession(launch(str(_REFERENCE_APP), connect=False), self.id()) as app:
            descriptor = json.loads(app.descriptor_path().read_text())
            transport = default_transport(descriptor["socket"])
            transport.connect()
            client = McpClient(descriptor["socket"], None, transport)
            # assert: the post-handshake guard refuses a request on a fresh connection
            with self.assertRaises(McpError) as context:
                client.list_tools()
            self.assertIn("authentication failed", str(context.exception))
            # cleanup: release the direct transport
            transport.close()

    def test_a_second_client_can_connect_after_the_first_closes(self) -> None:
        # arrange: launch without a client so both connections use the real host
        with TestSession(launch(str(_REFERENCE_APP), connect=False), self.id()) as app:
            descriptor = json.loads(app.descriptor_path().read_text())
            token = Path(descriptor["token"]).read_text().strip()
            for attempt in range(2):
                client = McpClient(descriptor["socket"], token)
                try:
                    client.connect()
                    self.assertEqual(client.server_info()["name"], "albor")
                finally:
                    client.close()

    def test_allow_list_limits_the_tool_surface(self) -> None:
        # arrange: launch the fixture application
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            # act: read the advertised tools
            tools = app.client().list_tools()
            names = {tool["name"] for tool in tools}
            # assert: the standard surface is exactly the permitted set
            self.assertEqual(names, _STANDARD_TOOLS)
            self.assertEqual(len(tools), 21)
            # assert
            with self.assertRaises(McpError) as context:
                app.client().call_tool("internal.hidden")
            self.assertIn("no such command: internal.hidden", str(context.exception))

    def test_reference_session_drives_the_sample_form(self) -> None:
        # arrange: launch the generated form through the real host
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            client = app.client()
            # assert: the title button is reachable by its author assigned id
            self.assertEqual(client.call_tool("semantic.find", {"id": "form_press"}), "button press me")
            bounds = client.bounds("form_press")
            self.assertGreater(bounds["width"], 0)
            self.assertGreater(bounds["y"], 0)
            # assert: the typed reads answer the sample's starting values
            self.assertAlmostEqual(float(client.value("form_level")), _INITIAL_LEVEL)
            self.assertEqual(client.value("form_armed"), "no")
            self.assertEqual(client.value("form_name"), "")
            # act: type into the field through the keyboard edit path
            app.get_by_id("form_name").type_text("Ada Lovelace")
            # assert: the typed value is what the field now holds
            expect(app.get_by_id("form_name")).to_have_value("Ada Lovelace")
            # act: click the button and then press return while it is focused
            app.get_by_id("form_press").click_input()
            expect(app.get_by_id("form_presses")).to_have_name("presses 1")
            client.input_key("return")
            expect(app.get_by_id("form_presses")).to_have_name("presses 2")
            # act: drag the slider from a quarter to three quarters across
            slider = client.bounds("form_level")
            track_y = str(slider["y"] + slider["height"] * 0.5)
            press_x = str(slider["x"] + slider["width"] * 0.25)
            move_x = str(slider["x"] + slider["width"] * 0.75)
            client.input_pointer("form_level", "press", press_x, track_y)
            client.input_pointer("form_level", "move", move_x, track_y)
            client.input_pointer("form_level", "release", move_x, track_y)
            # assert: the drag moved the value past its midpoint
            app.wait_for_condition(lambda: float(client.value("form_level")) > _INITIAL_LEVEL, timeout=5.0, message="expected the drag to move the slider past its midpoint")
            # assert: the frame is a png with positive dimensions in its header
            png = client.screenshot()
            self.assertTrue(png.startswith(_PNG_SIGNATURE))
            self.assertEqual(png[12:16], b"IHDR")
            self.assertGreater(struct.unpack(">II", png[16:24])[0], 0)
            self.assertGreater(struct.unpack(">II", png[16:24])[1], 0)
            # assert
            with self.assertRaises(McpError) as context:
                client.call_tool("semantic.find", {"id": "form_missing"})
            self.assertIn("no node with id: form_missing", str(context.exception))

    def test_the_popup_surface_presents_alpha_and_keeps_it_after_a_background_write(self) -> None:
        # arrange: launch the fixture application through the real host
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            client = app.client()
            # assert: the ordinary window owns its pixels, so its frame is opaque (§5.3)
            width, height, pixels = _decode_png(client.screenshot())
            self.assertEqual(pixels[3], 255, "the ordinary window should present an opaque frame")
            # act: open the native popup the fixture declares, whose card reserves the cast margin (§5.2)
            client.call_tool("command.invoke", {"id": "test.popup"})

            def popup_frame() -> bytes | None:
                # the popup presents its first frame on the pump after the command, so a read may be refused
                try:
                    return client.screenshot(popup=True)
                except McpError as error:
                    # only the not-yet-presented and not-yet-bound states are retried, so a real failure surfaces
                    if "has not presented" in str(error) or "no popup is bound" in str(error):
                        return None
                    raise

            # assert: the popup presented a frame before the capture is read (§6.1)
            app.wait_for_condition(lambda: popup_frame() is not None, timeout=5.0, message="expected the popup to present a frame")
            frame = popup_frame()
            self.assertIsNotNone(frame, "the popup should present a frame")
            width, height, pixels = _decode_png(frame)
            # assert: the popup window is the card plus the margin on both axes (§5.2)
            self.assertEqual(width, 200 + _POPUP_INSET * 2)
            self.assertEqual(height, 120 + _POPUP_INSET * 2)
            # assert: the window corner and the transparent margin carry no alpha (§5.2)
            self.assertEqual(pixels[3], 0, "the popup corner should be transparent")
            margin = ((height // 2) * width + 2) * 4
            self.assertEqual(pixels[margin + 3], 0, "the popup margin should be transparent")
            # assert: the card is opaque where it paints over the margin (§6.2)
            card = ((height // 2) * width + _POPUP_INSET + 2) * 4
            self.assertEqual(pixels[card + 3], 255, "the popup card should be opaque")
            centre = ((height // 2) * width + width // 2) * 4
            self.assertEqual(pixels[centre + 3], 255, "the popup card centre should be opaque")
            # assert: the card cast paints into the margin the popup reserved (§5.2, §6.2)
            cast = ((_POPUP_INSET + 120 + 4) * width + width // 2) * 4
            self.assertGreater(pixels[cast + 3], 0, "the popup cast should paint in the reserved margin")
            self.assertLess(pixels[cast + 3], 255, "the popup cast should stay translucent")
            # act: sample the published frame counter, which only advances when a popup frame presents (§6.1)
            before = client.call_tool("command.get", {"id": "test.popup.frames"})
            # act: rewrite the popup clear, which a theme change does (§8.4)
            client.call_tool("command.invoke", {"id": "test.popup.background"})
            # assert: the rewrite reached the surface, which a new frame proves (§6.1)
            app.wait_for_condition(
                lambda: client.call_tool("command.get", {"id": "test.popup.frames"}) != before,
                timeout=5.0,
                message="expected the rewritten popup clear to present a new frame",
            )
            frame = popup_frame()
            self.assertIsNotNone(frame, "the popup should present a frame after the rewrite")
            width, height, pixels = _decode_png(frame)
            # assert: the popup still clears transparent, because the surface carries alpha (§5.2)
            self.assertEqual(pixels[3], 0, "the rewritten clear must stay transparent on a popup")
            centre = ((height // 2) * width + width // 2) * 4
            self.assertEqual(pixels[centre + 3], 255, "the card should stay opaque after the rewrite")

    def test_an_open_menu_becomes_the_active_semantic_tree(self) -> None:
        # arrange: launch the fixture and open the menu popup the host exposes (§5.1, §10.3)
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            client = app.client()
            client.call_tool("command.invoke", {"id": "test.popup"})
            # assert: the popup menu becomes the active tree while it is open (§10.3)
            app.wait_for_condition(
                lambda: "menu_item popup_item Popup item" in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the open menu to become the active semantic tree",
            )
            tree = client.call_tool("semantic.tree")
            self.assertIn("menu - ", tree)
            self.assertIn("menu_item popup_item Popup item", tree)
            # assert: the row is addressable by its author id and exposes activation (§10.1, AD-11)
            self.assertEqual(client.call_tool("semantic.find", {"id": "popup_item"}), "menu_item Popup item")
            client.call_tool("semantic.invoke", {"id": "popup_item", "action": "activate"})
            self.assertEqual(client.call_tool("semantic.find", {"id": "popup_item"}), "menu_item Popup item invoked")
            # act: close the popup, which returns the active tree to the sample form (§5.1, §10.3)
            client.call_tool("command.invoke", {"id": "test.popup.close"})
            # assert: the main form is the active tree again, so the menu did not strand automation (§10.3)
            app.wait_for_condition(
                lambda: "button form_press" in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the sample form after the popup closed",
            )

    def test_an_open_menu_exposes_its_submenu_and_check_state(self) -> None:
        # arrange: launch the fixture and open the menu popup the host exposes (§5.1, §10.3)
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            client = app.client()
            client.call_tool("command.invoke", {"id": "test.popup"})
            app.wait_for_condition(
                lambda: "menu_item popup_more More" in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the open menu to expose its submenu row",
            )
            # assert: the submenu row and its marked sibling are addressable by id (§10.1, AD-11)
            self.assertEqual(client.call_tool("semantic.find", {"id": "popup_more"}), "menu_item More")
            self.assertEqual(client.call_tool("semantic.find", {"id": "popup_grid"}), "menu_item Grid")
            self.assertEqual(client.call_tool("semantic.value", {"id": "popup_grid"}), "yes")
            # act: expand the branch through the semantic action a reader or client uses (§10.1, §18.2)
            client.call_tool("semantic.invoke", {"id": "popup_more", "action": "expand"})
            app.wait_for_condition(
                lambda: "menu_item popup_zoom Zoom In" in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the expanded submenu row in the active tree",
            )
            tree = client.call_tool("semantic.tree")
            # assert: the parent announces the expanded state and the child row is reachable (§10.1, §18.2)
            self.assertIn("menu_item popup_more More expanded", tree)
            self.assertEqual(client.call_tool("semantic.find", {"id": "popup_zoom"}), "menu_item Zoom In")
            # act: collapse the branch again, which removes the child from the visible tree (§18.2)
            client.call_tool("semantic.invoke", {"id": "popup_more", "action": "collapse"})
            app.wait_for_condition(
                lambda: "menu_item popup_zoom Zoom In" not in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the collapsed submenu to leave the active tree",
            )
            # cleanup: close the popup and return to the sample form (§5.1, §10.3)
            client.call_tool("command.invoke", {"id": "test.popup.close"})

    def test_a_command_that_closes_the_last_window_answers_before_the_host_stops(self) -> None:
        # arrange: launch the fixture, whose shell declares the command that closes its only window
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            # act: invoke the command that closes the last window
            answer = app.client().call_tool("command.invoke", {"id": "test.exit"})
            # assert: the reply arrived before the host stopped serving
            self.assertEqual(answer, "")
            # assert: the window closed, so the fixture exited with it
            app.wait_for_condition(lambda: not app.is_running(), timeout=5.0, message="expected the exit command to close the application")

    def test_a_text_field_opens_the_standard_editing_menu(self) -> None:
        # arrange: launch the fixture and give the field a selected value (§8.3)
        with TestSession(launch(str(_REFERENCE_APP)), self.id()) as app:
            client = app.client()
            client.set_value("form_name", "hello")
            client.call_tool("input.click", {"id": "form_name"})
            # act: the menu key opens the declarative menu at the field centre (§8.3)
            client.input_key("menu")
            app.wait_for_condition(
                lambda: "standard_select_all" in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the field menu to become the active semantic tree",
            )
            tree = client.call_tool("semantic.tree")
            # assert: the standard group and the declaration row are both present (§8.3)
            self.assertIn("menu - ", tree)
            self.assertIn("menu_item standard_cut Cut", tree)
            self.assertIn("menu_item standard_copy Copy", tree)
            self.assertIn("menu_item standard_paste Paste", tree)
            self.assertIn("menu_item standard_select_all Select All", tree)
            self.assertIn("menu_item form_clear_name Clear name", tree)
            self.assertNotIn("standard_undo", tree)
            self.assertEqual(client.call_tool("semantic.find", {"id": "form_clear_name"}), "menu_item Clear name")
            # act: invoke the declared local action, which closes the menu before the field edit (§5.1, §8.3)
            client.invoke("form_clear_name")
            app.wait_for_condition(
                lambda: "textfield form_name" in client.call_tool("semantic.tree"),
                timeout=5.0,
                message="expected the form after the standard action closed the menu",
            )
            # assert: the edit reached the field, so the menu ran the same operation as the chord (§8.3)
            self.assertEqual(client.value("form_name"), "")


if __name__ == "__main__":
    unittest.main()
