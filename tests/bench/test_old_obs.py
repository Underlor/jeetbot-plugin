"""R38: OBS older than 31.1 (the 30.2.3 image: `run.sh 30 -k refuses`). The plugin declines to load with one log line
and OBS carries on."""
import os

import pytest

from lib import obsbench
from lib.obsbench import leak_count, log

pytestmark = pytest.mark.skipif(os.environ.get("BENCH_OBS_SERIES") != "30", reason="runs on the 30.2.3 image only")


@pytest.fixture(autouse=True)
def obs(bench):
    """Replaces the shared fixture: the refusal is an error line from the plugin, which that one forbids."""
    bench.reset_config()
    bench.ensure_obs()
    yield bench
    exit_code = bench.stop_obs() if obsbench.obs_running() else None
    text = log()
    assert "Not all sources were cleared" not in text
    assert exit_code == 0, f"OBS exit code {exit_code} after SIGINT"
    assert leak_count(text) == bench.baseline_leaks()


def test_refuses_old_obs(bench):
    """A crash or a half-loaded plugin on unsupported OBS: instead the plugin answers with one error line, creates no
    twin, registers nothing, and OBS keeps running with the collection loaded."""
    text = log()
    refusals = [ln for ln in text.splitlines() if "[jeetbot]" in ln and "too old" in ln]
    assert len(refusals) == 1, refusals
    assert refusals[0].startswith("error:") and "30.2.3" in refusals[0]
    assert "[jeetbot] loaded" not in text
    assert "twin created" not in text
    assert "bench interface registered" not in text
    assert bench.ws.get_version().obs_version == "30.2.3"
    bench.add_media()  # OBS works normally
    assert any(i["inputName"] == "media" for i in bench.ws.get_input_list().inputs)
