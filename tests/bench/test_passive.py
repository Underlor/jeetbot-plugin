"""The plugin loaded and nothing touched: stock monitoring and the recording behave as without it (R1)."""
import time

from lib.obsbench import TOL, log

# media (1 kHz, -12 dBFS) at fader 0, -6 and -20 dB: stock monitor level and recording level, dBFS RMS
STOCK_LEVELS = [(0, -15.01, -15.02), (-6, -21.01, -21.02), (-20, -35.02, -35.03)]


def test_passive_plugin_loaded(bench):
    assert "[jeetbot] loaded" in log()


def test_passive_matches_stock(bench):
    bench.add_media()
    bench.mute_others("media")
    bench.ws.set_input_mute("media", False)
    bench.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    for fader, mon_ref, rec_ref in STOCK_LEVELS:
        bench.ws.set_input_volume("media", vol_db=float(fader))
        time.sleep(1)
        mon, rec = bench.measure()
        print(f"fader {fader}: monitor {mon:.2f} recording {rec:.2f}")
        assert abs(mon - mon_ref) <= TOL, f"monitor {mon:.2f} dB at fader {fader}, expected {mon_ref}"
        assert abs(rec - rec_ref) <= TOL, f"recording {rec:.2f} dB at fader {fader}, expected {rec_ref}"

