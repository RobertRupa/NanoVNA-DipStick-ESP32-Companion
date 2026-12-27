import unittest
from pathlib import Path

from tools.build_webgui import build_webgui


PROJECT_ROOT = Path(__file__).resolve().parents[1]
BATTERY_SOURCE = (PROJECT_ROOT / "main" / "battery_monitor.c").read_text()
USER_LED_SOURCE = (PROJECT_ROOT / "main" / "xiao_c5_user_led.c").read_text()
WEB_SERVER_SOURCE = (PROJECT_ROOT / "main" / "web_server.c").read_text()
WEBGUI_SOURCE = build_webgui(
    PROJECT_ROOT / "main" / "webgui.html",
    PROJECT_ROOT / "main" / "webgui",
)


class BatteryMonitorTest(unittest.TestCase):
    def test_c5_adc_uses_board_sense_and_enable_pins(self):
        self.assertIn("#define BATTERY_SENSE_GPIO GPIO_NUM_26", BATTERY_SOURCE)
        self.assertIn("#define BATTERY_ADC_CHANNEL ADC_CHANNEL_5", BATTERY_SOURCE)
        self.assertIn("BATTERY_DIVIDER_MULTIPLIER 2", BATTERY_SOURCE)
        self.assertIn("BATTERY_SAMPLE_COUNT 16", BATTERY_SOURCE)

    def test_voltage_sense_is_disabled_after_sampling(self):
        self.assertIn("gpio_set_level(BATTERY_SENSE_GPIO, 1)", BATTERY_SOURCE)
        self.assertIn("gpio_set_level(BATTERY_SENSE_GPIO, 0)", BATTERY_SOURCE)
        self.assertIn("adc_oneshot_get_calibrated_result", BATTERY_SOURCE)

    def test_user_led_uses_gpio_27_active_low_and_defaults_off(self):
        self.assertIn("#define USER_LED_GPIO GPIO_NUM_27", USER_LED_SOURCE)
        self.assertIn("#define USER_LED_ON_LEVEL 0", USER_LED_SOURCE)
        self.assertIn("#define USER_LED_OFF_LEVEL 1", USER_LED_SOURCE)
        self.assertIn("USER_LED_OFF_LEVEL", USER_LED_SOURCE)

    def test_user_led_api_is_authenticated_and_registered(self):
        self.assertIn("static esp_err_t user_led_handler", WEB_SERVER_SOURCE)
        self.assertIn("if (!require_authorization(request))", WEB_SERVER_SOURCE)
        self.assertIn("\"/api/v1/user-led\"", WEB_SERVER_SOURCE)

    def test_webgui_can_read_and_toggle_user_led(self):
        self.assertIn('id="userLedToggle"', WEBGUI_SOURCE)
        self.assertIn("api('/api/v1/user-led')", WEBGUI_SOURCE)
        self.assertIn("api('/api/v1/user-led', 'POST'", WEBGUI_SOURCE)
        self.assertIn("ADC_CRL (GPIO26)", WEBGUI_SOURCE)

    def test_battery_endpoint_requires_auth_and_marks_charge_state_unavailable(self):
        self.assertIn("static esp_err_t battery_status_handler", WEB_SERVER_SOURCE)
        self.assertIn("if (!require_authorization(request))", WEB_SERVER_SOURCE)
        self.assertIn('"charging_status_available", false', WEB_SERVER_SOURCE)
        self.assertIn('"/api/v1/battery"', WEB_SERVER_SOURCE)

    def test_webgui_renders_live_battery_telemetry(self):
        self.assertIn("api('/api/v1/battery')", WEBGUI_SOURCE)
        self.assertIn('id="batteryVoltage"', WEBGUI_SOURCE)
        self.assertIn('id="batteryPresence"', WEBGUI_SOURCE)


if __name__ == "__main__":
    unittest.main()