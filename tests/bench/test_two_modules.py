"""The two modules, «Jeetbot Volume» (jeetbot) and «JeetBot» (jeetbot-link), together and each alone (R119). Every
start links both into OBS unless it names one with JBB_ONLY (entry.sh)."""
import subprocess

from lib.obsbench import leak_count, log, log_count
from saved import assert_level, play_own

VOLUME_SO = "/plugins/jeetbot/bin/64bit/jeetbot.so"


def test_two_modules_load(bench):
    """R119: side by side both modules load, each under its own log prefix and from its own binary, and both unload."""
    assert log_count("[jeetbot] loaded ") == 1
    assert log_count("[jeetbot-link] loaded ") == 1
    assert [ln for ln in log().splitlines() if "[jeetbot-link] loaded " in ln][0].endswith("jeetbot-link.so")
    assert bench.state() is not None  # the volume module answers
    assert bench.stop_obs() == 0
    assert log_count("[jeetbot] unloaded") == 1
    assert log_count("[jeetbot-link] unloaded") == 1
    assert leak_count(log()) == bench.baseline_leaks()
    bench.restart_obs()


def test_link_module_uses_its_own_libcurl(bench):
    """R119: OBS has the system's libcurl loaded, which has no WebSocket; the «JeetBot» module uses the one built into
    it."""
    assert log_count("[jeetbot-link] network: libcurl/8.12.1 OpenSSL") == 1
    assert [ln for ln in log().splitlines() if "[jeetbot-link] network: " in ln][0].endswith(", wss")


def test_volume_alone(bench):
    """R119: without the «JeetBot» module the volume module loads and plays a source at its own level."""
    bench.restart_obs(env={"JBB_ONLY": "jeetbot"})
    assert log_count("[jeetbot] loaded ") == 1
    assert "[jeetbot-link]" not in log()
    play_own(bench, "media", db=-10)
    assert_level(bench, -10)


def test_link_alone(bench):
    """R119: without the volume module the «JeetBot» module loads and unloads, and OBS works as usual."""
    bench.restart_obs(env={"JBB_ONLY": "jeetbot-link"})
    assert log_count("[jeetbot-link] loaded ") == 1
    assert "[jeetbot] " not in log()
    bench.add_media()
    assert any(i["inputName"] == "media" for i in bench.ws.get_input_list().inputs)
    assert bench.stop_obs() == 0
    assert log_count("[jeetbot-link] unloaded") == 1
    assert leak_count(log()) == bench.baseline_leaks()
    bench.restart_obs()


def test_volume_module_has_no_curl(bench):
    """R119: the volume module opens no network connection; its binary does not even depend on libcurl."""
    out = subprocess.run(["ldd", VOLUME_SO], capture_output=True, text=True, check=True).stdout
    assert "libobs.so" in out  # the list is the real one
    assert "libcurl" not in out, out
    with open(VOLUME_SO, "rb") as f:  # and carries no copy of its own, as the other module does
        assert b"Sec-WebSocket-Key" not in f.read()
    with open(VOLUME_SO.replace("jeetbot", "jeetbot-link"), "rb") as f:
        assert b"Sec-WebSocket-Key" in f.read()
