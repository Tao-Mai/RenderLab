from dataclasses import dataclass

from imgui_bundle import imgui
import slangpy as spy


kKeyNames = {
    **{f"key{digit}": f"_{digit}" for digit in range(10)},
    "left": "left_arrow",
    "right": "right_arrow",
    "up": "up_arrow",
    "down": "down_arrow",
    "left_control": "left_ctrl",
    "right_control": "right_ctrl",
    "keypad_del": "keypad_decimal",
}
kKeys = {
    key: imgui.Key.__members__[imguiName]
    for name, key in spy.KeyCode.__members__.items()
    if (imguiName := kKeyNames.get(name, name)) in imgui.Key.__members__
}
kMouseButtons = {
    spy.MouseButton.left: imgui.MouseButton_.left,
    spy.MouseButton.right: imgui.MouseButton_.right,
    spy.MouseButton.middle: imgui.MouseButton_.middle,
}
kCursorShapes = {
    imgui.MouseCursor_.text_input: spy.CursorShape.ibeam,
    imgui.MouseCursor_.resize_ew: spy.CursorShape.hresize,
    imgui.MouseCursor_.resize_ns: spy.CursorShape.vresize,
    imgui.MouseCursor_.hand: spy.CursorShape.hand,
}


@dataclass(frozen=True)
class CameraNavigation:
    mouseDelta: tuple[float, float]
    scroll: float
    movement: tuple[int, int, int]
    sprint: bool


class EditorInput:
    def __init__(self, window: spy.Window):
        self.window = window
        self.freeMovement = False
        window.on_keyboard_event = self.onKeyboard
        window.on_mouse_event = self.onMouse

    def reset(self):
        self.freeMovement = False
        self.window.cursor_mode = spy.CursorMode.normal

    def close(self):
        self.reset()
        self.window.on_keyboard_event = None
        self.window.on_mouse_event = None

    def onKeyboard(self, event: spy.KeyboardEvent):
        io = imgui.get_io()
        if event.type == spy.KeyboardEventType.input:
            io.add_input_character(event.codepoint)
            return

        io.add_key_event(imgui.Key.im_gui_mod_shift, event.has_modifier(spy.KeyModifier.shift))
        io.add_key_event(imgui.Key.im_gui_mod_ctrl, event.has_modifier(spy.KeyModifier.ctrl))
        io.add_key_event(imgui.Key.im_gui_mod_alt, event.has_modifier(spy.KeyModifier.alt))

        if event.type == spy.KeyboardEventType.key_repeat:
            return

        pressed = event.type == spy.KeyboardEventType.key_press
        if event.key == spy.KeyCode.escape and pressed and not event.mods:
            self.window.close()

        key = kKeys.get(event.key)
        if key is not None:
            io.add_key_event(key, pressed)

    def onMouse(self, event: spy.MouseEvent):
        io = imgui.get_io()
        if event.is_move():
            io.add_mouse_pos_event(event.pos.x, event.pos.y)
        elif event.is_scroll():
            io.add_mouse_wheel_event(event.scroll.x, event.scroll.y)
        elif event.button in kMouseButtons:
            io.add_mouse_button_event(kMouseButtons[event.button], event.is_button_down())

    def cameraNavigation(self) -> CameraNavigation | None:
        io = imgui.get_io()
        wasLooking = self.window.cursor_mode == spy.CursorMode.disabled
        inputEnabled = wasLooking or not (io.want_capture_mouse or io.want_capture_keyboard)

        if inputEnabled and not io.key_mods and imgui.is_key_pressed(imgui.Key.v, repeat=False):
            self.freeMovement = not self.freeMovement

        looking = self.freeMovement or (inputEnabled and imgui.is_mouse_down(imgui.MouseButton_.right))
        if looking != wasLooking:
            self.window.cursor_mode = spy.CursorMode.disabled if looking else spy.CursorMode.normal

        if not looking:
            self.window.cursor_shape = kCursorShapes.get(imgui.get_mouse_cursor(), spy.CursorShape.arrow)
            return None

        held = imgui.is_key_down
        movement = (
            held(imgui.Key.w) - held(imgui.Key.s),
            held(imgui.Key.d) - held(imgui.Key.a),
            held(imgui.Key.e) - held(imgui.Key.q),
        )
        delta = (io.mouse_delta.x, io.mouse_delta.y) if wasLooking else (0.0, 0.0)
        return CameraNavigation(delta, io.mouse_wheel, movement, io.key_shift)
