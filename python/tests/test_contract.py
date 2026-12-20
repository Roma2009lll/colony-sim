import math
import threading
import time
from typing import Callable

import pytest

import colony_py as cp


def wait_until(
    predicate: Callable[[], bool],
    timeout: float = 2.0,
    step: float = 0.005,
) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(step)
    return predicate()


def make_world() -> cp.World:
    world = cp.World(6, 6, cp.Cell(1, 1))
    world.set_tile(cp.Cell(0, 0), cp.TerrainType.Storage)
    world.set_tile(cp.Cell(5, 5), cp.TerrainType.Ground, cp.ResourceType.Food, 50)
    assert world.check_invariants()
    return world


def make_config(food_weight: int = 50) -> cp.SimulationConfig:
    cfg = cp.SimulationConfig()
    cfg.initial_food_weight = food_weight
    cfg.hunger_rate = 0.0
    return cfg


def make_runner(
    *,
    food_weight: int = 50,
    tps: float = 100.0,
    seed: int = 42,
) -> cp.Runner:
    return cp.Runner(
        world=make_world(),
        agents=[cp.Agent(1, cp.Cell(1, 1))],
        seed=seed,
        config=make_config(food_weight),
        ticks_per_second=tps,
    )


def log_contains_balance(
    log: cp.CommandLog, max_tick: int, expected_weight: int
) -> bool:
    for tick in range(max_tick + 1):
        for cmd in log.commands_for_tick(tick):
            if isinstance(cmd, cp.SetBalance) and cmd.food_weight == expected_weight:
                return True
    return False


def log_contains_directive(log: cp.CommandLog, max_tick: int, cell: cp.Cell) -> bool:
    for tick in range(max_tick + 1):
        for cmd in log.commands_for_tick(tick):
            if isinstance(cmd, cp.MarkDirective) and cmd.cell == cell:
                return True
    return False


def test_initial_state_and_world_bounds() -> None:
    world = make_world()
    with pytest.raises(IndexError):
        world.get_tile(cp.Cell(99, 99))
    with pytest.raises(IndexError):
        world.set_tile(cp.Cell(99, 99), cp.TerrainType.Wall)

    with make_runner(food_weight=60, tps=15.0) as runner:
        assert runner.state() == cp.RunnerState.Idle
        assert runner.run_id() == 1
        assert runner.ticks_per_second() == pytest.approx(15.0)
        assert runner.error_message() == ""

        snap = runner.latest_snapshot()
        assert snap is not None
        assert snap.run_id == 1
        assert snap.tick == 0
        assert snap.food_weight == 60
        assert len(snap.agents) == 1
        assert snap.agents[0].id == 1
        assert snap.agents[0].position == cp.Cell(1, 1)
        assert len(snap.resource_tiles) == 1
        assert snap.resource_tiles[0].position == cp.Cell(5, 5)
        assert snap.resource_tiles[0].resource == cp.ResourceType.Food
        assert snap.resource_tiles[0].amount == 50
        assert snap.stats.alive_agents == 1


@pytest.mark.parametrize("bad_tps", [0.0, -1.0, math.nan, math.inf, -math.inf])
def test_invalid_tps_raises_value_error(bad_tps: float) -> None:
    with pytest.raises(ValueError):
        make_runner(tps=bad_tps)

    with make_runner(tps=10.0) as runner:
        with pytest.raises(ValueError):
            runner.set_ticks_per_second(bad_tps)
        assert runner.ticks_per_second() == pytest.approx(10.0)


def test_snapshot_is_readonly_and_isolated_from_mutation() -> None:
    with make_runner(tps=100.0) as runner:
        snap0 = runner.latest_snapshot()

        with pytest.raises(AttributeError):
            snap0.tick = 999  # type: ignore[misc]
        with pytest.raises(AttributeError):
            snap0.stats.alive_agents = 999  # type: ignore[misc]
        with pytest.raises(AttributeError):
            snap0.agents[0].hunger = 99.0  # type: ignore[misc]

        copied_agents = snap0.agents
        copied_agents.clear()
        assert len(runner.latest_snapshot().agents) == 1

        runner.start()
        assert wait_until(lambda: runner.latest_snapshot().tick >= 3)
        assert snap0.tick == 0
        assert runner.latest_snapshot().tick >= 3


def test_lifecycle_start_pause_resume_stop() -> None:
    runner = make_runner(tps=100.0)
    try:
        runner.start()
        assert runner.state() == cp.RunnerState.Running
        assert wait_until(lambda: runner.latest_snapshot().tick >= 3)

        runner.pause()
        assert runner.state() == cp.RunnerState.Paused
        time.sleep(0.03)
        paused_tick = runner.latest_snapshot().tick
        time.sleep(0.08)
        assert runner.latest_snapshot().tick == paused_tick

        runner.resume()
        assert runner.state() == cp.RunnerState.Running
        assert wait_until(lambda: runner.latest_snapshot().tick > paused_tick)

        runner.stop()
        assert runner.state() == cp.RunnerState.Stopped
        runner.stop()
        runner.start()
        assert runner.state() == cp.RunnerState.Stopped
    finally:
        runner.stop()


def test_commands_and_recorded_log() -> None:
    with make_runner(food_weight=50, tps=100.0) as runner:
        runner.start()
        assert wait_until(lambda: runner.latest_snapshot().tick >= 1)

        id1 = runner.enqueue_command(cp.SetBalance(80))
        id2 = runner.enqueue_command(cp.MarkDirective(cp.Cell(5, 5)))
        assert id2 > id1

        assert wait_until(lambda: runner.latest_snapshot().food_weight == 80)
        assert wait_until(
            lambda: any(
                t.target_cell == cp.Cell(5, 5) and t.priority == cp.TaskPriority.Directive
                for t in runner.latest_snapshot().tasks
            )
        )

        snap = runner.latest_snapshot()
        log = runner.recorded_log()
        assert log_contains_balance(log, snap.tick, 80)
        assert log_contains_directive(log, snap.tick, cp.Cell(5, 5))

        directive = next(
            t for t in snap.tasks if t.target_cell == cp.Cell(5, 5)
        )
        # CancelTask приймає як int, так і TaskId
        id3 = runner.enqueue_command(cp.CancelTask(directive.id))
        id4 = runner.enqueue_command(cp.CancelTask(cp.TaskId(9999)))
        assert id3 > id2
        assert id4 > id3


def test_reset_in_idle_paused_running_and_stopped() -> None:
    runner = make_runner(food_weight=50, tps=100.0)
    try:
        # Reset у Idle очищає чергу
        runner.enqueue_command(cp.SetBalance(91))
        runner.reset()
        assert runner.run_id() == 2
        assert runner.latest_snapshot().tick == 0

        runner.start()
        assert wait_until(lambda: runner.latest_snapshot().tick >= 3)
        assert runner.latest_snapshot().food_weight == 50

        # Reset у Paused повертає tick == 0 і чистить лог
        runner.enqueue_command(cp.SetBalance(82))
        assert wait_until(lambda: runner.latest_snapshot().food_weight == 82)
        prev_tick = runner.latest_snapshot().tick
        runner.pause()
        time.sleep(0.02)
        runner.reset()
        assert wait_until(lambda: runner.latest_snapshot().run_id == 3)
        assert runner.state() == cp.RunnerState.Paused
        assert runner.latest_snapshot().tick == 0
        assert runner.latest_snapshot().food_weight == 50
        assert not log_contains_balance(runner.recorded_log(), prev_tick, 82)

        # Reset у Running збільшує run_id
        runner.resume()
        runner.enqueue_command(cp.SetBalance(77))
        assert wait_until(lambda: runner.latest_snapshot().food_weight == 77)
        runner.reset()
        assert wait_until(lambda: runner.latest_snapshot().run_id == 4)
        assert runner.state() == cp.RunnerState.Running
        assert runner.latest_snapshot().food_weight == 50

        # Inline reset у Stopped
        runner.stop()
        runner.reset()
        assert runner.state() == cp.RunnerState.Stopped
        assert runner.run_id() == 5
        assert runner.latest_snapshot().tick == 0
    finally:
        runner.stop()


def test_stop_releases_gil_and_exits_fast_with_slow_tps() -> None:
    runner = make_runner(tps=0.05)  # 1 такт на 20 секунд
    errors: list[BaseException] = []
    stop_flag = threading.Event()

    def reader() -> None:
        try:
            while not stop_flag.is_set():
                snap = runner.latest_snapshot()
                assert snap is not None
                assert snap.run_id >= 1
        except BaseException as exc:  # pragma: no cover
            errors.append(exc)

    runner.start()
    assert wait_until(lambda: runner.latest_snapshot().tick >= 1)

    t = threading.Thread(target=reader)
    t.start()
    start = time.monotonic()
    runner.stop()
    elapsed = time.monotonic() - start
    stop_flag.set()
    t.join(timeout=2.0)

    assert not errors
    assert not t.is_alive()
    assert elapsed < 1.0