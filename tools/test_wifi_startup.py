import unittest
from pathlib import Path


PROJECT_ROOT = Path(__file__).resolve().parents[1]
WIFI_MANAGER_SOURCE = (PROJECT_ROOT / "main" / "wifi_manager.c").read_text()


def function_body(source, declaration):
    start = source.index(declaration)
    opening_brace = source.index("{", start)
    depth = 0
    for index in range(opening_brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening_brace + 1:index]
    raise AssertionError(f"Unterminated function: {declaration}")


class WifiStartupTest(unittest.TestCase):
    def test_saved_wifi_reconnect_does_not_block_ap_startup(self):
        init = function_body(WIFI_MANAGER_SOURCE, "esp_err_t wifi_manager_init(void)")

        self.assertIn("start_access_point()", init)
        self.assertIn("xTaskCreate(saved_wifi_connect_task", init)
        self.assertNotIn("connect_station(", init)

    def test_saved_wifi_task_keeps_ap_until_station_connection_succeeds(self):
        task = function_body(
            WIFI_MANAGER_SOURCE,
            "static void saved_wifi_connect_task(void *arg)",
        )

        self.assertIn("connect_station(", task)
        self.assertIn("esp_wifi_set_mode(WIFI_MODE_STA)", task)
        self.assertIn("captive_portal_stop()", task)

    def test_cpu_default_is_reduced_to_160_mhz(self):
        defaults = (PROJECT_ROOT / "sdkconfig.defaults").read_text()

        self.assertIn("CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160=y", defaults)


if __name__ == "__main__":
    unittest.main()