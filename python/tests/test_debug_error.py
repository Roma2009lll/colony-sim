import time

import colony_py as cp

MAP = "#####\n#@.F#\n#S..#\n#####\n"


def wait_until(predicate, timeout=3.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(0.005)
    return predicate()


def make_runner() -> cp.Runner:
    world = cp.MapLoader.load_from_string(MAP)
    return cp.Runner(world, [cp.Agent(1, world.start_position())], 1, cp.SimulationConfig(), 500.0)


def test_without_env_variable_nothing_fails(monkeypatch) -> None:
    monkeypatch.delenv("COLONY_DEBUG_FAIL_AT_TICK", raising=False)
    with make_runner() as runner:
        runner.start()
        assert wait_until(lambda: runner.latest_snapshot().tick >= 30)
        assert runner.state() == cp.RunnerState.Running


def test_debug_trigger_gives_error_once_and_reset_recovers(monkeypatch) -> None:
    monkeypatch.setenv("COLONY_DEBUG_FAIL_AT_TICK", "5")
    with make_runner() as runner:
        runner.start()
        assert wait_until(lambda: runner.state() == cp.RunnerState.Error)
        assert "debug" in runner.error_message()

        runner.reset()
        assert wait_until(lambda: runner.state() == cp.RunnerState.Paused)
        assert runner.error_message() == ""
        runner.resume()
        assert wait_until(lambda: runner.latest_snapshot().tick >= 30)
        assert runner.state() == cp.RunnerState.Running


def test_invalid_env_value_is_ignored(monkeypatch) -> None:
    monkeypatch.setenv("COLONY_DEBUG_FAIL_AT_TICK", "abc")
    with make_runner() as runner:
        runner.start()
        assert wait_until(lambda: runner.latest_snapshot().tick >= 20)
        assert runner.state() == cp.RunnerState.Running
