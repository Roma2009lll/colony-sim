import time
from pathlib import Path
from typing import Callable

import pytest

import colony_py as cp

MAP = "#######\n#@..F.#\n#.##..#\n#S..T.#\n#######\n"


def wait_until(
    predicate: Callable[[], bool], timeout: float = 3.0, step: float = 0.005
) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(step)
    return predicate()


def make_runner(tps: float = 200.0) -> cp.Runner:
    world = cp.MapLoader.load_from_string(MAP)
    cfg = cp.SimulationConfig()
    cfg.hunger_rate = 0.0
    return cp.Runner(
        world=world,
        agents=[cp.Agent(1, world.start_position())],
        seed=7,
        config=cfg,
        ticks_per_second=tps,
    )


def test_contract_version_is_exposed() -> None:
    assert cp.CONTRACT_VERSION == 1


def test_map_loader_from_string_and_file(tmp_path: Path) -> None:
    world = cp.MapLoader.load_from_string(MAP)
    assert (world.width(), world.height()) == (7, 5)
    assert world.start_position() == cp.Cell(1, 1)
    assert world.get_tile(cp.Cell(0, 0)).terrain == cp.TerrainType.Wall
    assert world.get_tile(cp.Cell(1, 3)).terrain == cp.TerrainType.Storage
    assert world.get_tile(cp.Cell(4, 1)).resource == cp.ResourceType.Food
    assert world.get_tile(cp.Cell(4, 3)).resource == cp.ResourceType.Wood

    path = tmp_path / "map.txt"
    path.write_text(MAP)
    from_file = cp.MapLoader.load_from_file(str(path))
    assert (from_file.width(), from_file.height()) == (7, 5)


def test_map_loader_errors_become_python_exceptions(tmp_path: Path) -> None:
    with pytest.raises(ValueError):
        cp.MapLoader.load_from_string("")
    with pytest.raises(ValueError):
        cp.MapLoader.load_from_string("#.#\n#.\n")
    with pytest.raises(ValueError):
        cp.MapLoader.load_from_string("#@?#\n#S.#\n")
    with pytest.raises(RuntimeError):
        cp.MapLoader.load_from_file(str(tmp_path / "missing.txt"))


def test_cell_is_hashable_and_usable_as_dict_key() -> None:
    d = {cp.Cell(1, 2): "a"}
    assert d[cp.Cell(1, 2)] == "a"
    assert hash(cp.Cell(3, 4)) == hash(cp.Cell(3, 4))
    assert len({cp.Cell(1, 2), cp.Cell(1, 2), cp.Cell(2, 1)}) == 2


def test_static_map_is_available_and_stable_across_reset() -> None:
    with make_runner() as runner:
        sm = runner.static_map()
        assert (sm.width, sm.height) == (7, 5)
        assert sm.seed == 7
        assert sm.start_position == cp.Cell(1, 1)
        terrain = sm.terrain
        assert len(terrain) == 7 * 5
        assert terrain[0] == cp.TerrainType.Wall
        assert terrain[1 * 7 + 1] == cp.TerrainType.Ground
        assert sm.storage_cells == [cp.Cell(1, 3)]

        runner.reset()
        again = runner.static_map()
        assert again.terrain == terrain
        assert again.storage_cells == [cp.Cell(1, 3)]


def test_receipts_report_accepted_and_rejected_commands_with_reason() -> None:
    with make_runner() as runner:
        runner.start()
        ok_id = runner.enqueue_command(cp.MarkDirective(cp.Cell(4, 1)))
        oob_id = runner.enqueue_command(cp.MarkDirective(cp.Cell(99, 99)))
        none_id = runner.enqueue_command(cp.MarkDirective(cp.Cell(2, 1)))
        bad_id = runner.enqueue_command(cp.SetBalance(150))

        assert wait_until(lambda: len(runner.latest_snapshot().recent_receipts) >= 4)
        snap = runner.latest_snapshot()
        by_id = {r.command_id: r for r in snap.recent_receipts}

        assert by_id[ok_id].accepted and by_id[ok_id].reason == "None"
        assert not by_id[oob_id].accepted and by_id[oob_id].reason == "OutOfBounds"
        assert not by_id[none_id].accepted and by_id[none_id].reason == "NoResource"
        assert not by_id[bad_id].accepted and by_id[bad_id].reason == "InvalidBalance"
        assert all(r.applied_tick < snap.tick for r in snap.recent_receipts)
        assert any(
            t.target_cell == cp.Cell(4, 1) and t.priority == cp.TaskPriority.Directive
            for t in snap.tasks
        )

        runner.reset()
        assert wait_until(lambda: runner.latest_snapshot().run_id == 2)
        assert runner.latest_snapshot().recent_receipts == []
