"""Headless-перевірка GUI (QT_QPA_PLATFORM=offscreen) на справжньому ядрі.

Пропускається, якщо PySide6 не встановлено. Ігрової логіки тут немає: ми лише
перевіряємо, що вікно показує знімки, відправляє команди й коректно закривається.
"""

import os
import time
from pathlib import Path

import pytest

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
pytest.importorskip("PySide6")

import colony_py as cp  # noqa: E402
from PySide6.QtCore import QPoint, Qt  # noqa: E402
from PySide6.QtTest import QTest  # noqa: E402
from PySide6.QtWidgets import QApplication  # noqa: E402

from colony_ui import app as ui  # noqa: E402
from colony_ui import theme  # noqa: E402
from colony_ui.geometry import cell_origin  # noqa: E402

MAPS = Path(__file__).resolve().parents[2] / "tests" / "data" / "maps"
FOOD_CELL = (3, 2)  # кущ на valid_colony.txt
WALL_CELL = (0, 0)


@pytest.fixture(scope="session")
def qapp():
    app = QApplication.instance() or QApplication([])
    app.setStyleSheet(theme.STYLE)
    return app


@pytest.fixture
def window(qapp, monkeypatch):
    monkeypatch.delenv("COLONY_DEBUG_FAIL_AT_TICK", raising=False)
    made = []

    def make(*extra: str) -> ui.MainWindow:
        opts = ui.parse_args(["--map", str(MAPS / "valid_colony.txt"), "--tps", "300", *extra])
        win = ui.MainWindow(ui.build_runner(opts), "test", "test")
        win.show()
        made.append(win)
        QTest.qWait(30)
        return win

    yield make
    for win in made:
        win.close()


def wait_for(predicate, timeout: float = 5.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        QTest.qWait(10)
        if predicate():
            return True
    return predicate()


def click_cell(win: ui.MainWindow, cell: tuple[int, int], button=Qt.LeftButton) -> None:
    lay = win.view._layout()
    px, py = cell_origin(lay, *cell)
    QTest.mouseClick(win.view, button, Qt.NoModifier, QPoint(px + lay.cell // 2, py + lay.cell // 2))


def test_start_pause_resume_and_stats(window) -> None:
    win = window()
    assert win.runner.state() == cp.RunnerState.Idle
    win.on_primary()  # Старт
    assert wait_for(lambda: win.runner.latest_snapshot().tick >= 20)
    assert wait_for(lambda: win.panel._cards["tick"]._value.text() != "0")
    assert win.panel._cards["alive"]._value.text() == "3"

    win.on_primary()  # Пауза
    assert wait_for(lambda: win.runner.state() == cp.RunnerState.Paused)
    QTest.qWait(50)
    frozen = win.runner.latest_snapshot().tick
    QTest.qWait(150)
    assert win.runner.latest_snapshot().tick == frozen

    win.on_primary()  # Продовжити
    assert wait_for(lambda: win.runner.latest_snapshot().tick > frozen + 5)


def test_click_on_wall_shows_core_rejection_without_crashing(window) -> None:
    win = window()
    win.on_primary()
    click_cell(win, WALL_CELL)
    assert wait_for(lambda: any(not ok for _, ok in win._history))
    text, ok = list(win._history)[-1]
    assert not ok and "немає ресурсу" in text
    assert "немає ресурсу" in win.status.text()


def test_click_marks_directive_from_snapshot_and_second_click_cancels(window) -> None:
    win = window("--agents", "1", "--tps", "4")  # повільно: директива видна кілька секунд
    # Директива з'являється лише після підтвердження зі знімка: до старту її немає.
    click_cell(win, FOOD_CELL)
    assert win._directives == {}
    win.on_primary()
    assert wait_for(lambda: FOOD_CELL in win._directives)
    assert any("прийнято" in text and ok for text, ok in win._history)

    click_cell(win, FOOD_CELL)  # повторний клік по директиві скасовує її
    assert wait_for(lambda: FOOD_CELL not in win._directives)
    assert any("Скасувати" in text and ok for text, ok in win._history)


def test_right_click_without_directive_gives_hint(window) -> None:
    win = window()
    click_cell(win, (5, 5), Qt.RightButton)
    assert "немає директиви" in list(win._history)[-1][0]


def test_reset_changes_run_id_and_resyncs_balance(window) -> None:
    win = window()
    win.on_primary()
    win.panel._balance.setValue(90)
    assert wait_for(lambda: win.runner.latest_snapshot().food_weight == 90)
    first_run = win.runner.latest_snapshot().run_id
    win.on_reset()
    assert wait_for(lambda: win.runner.latest_snapshot().run_id == first_run + 1)
    assert wait_for(lambda: win._run_id == first_run + 1)
    assert win.runner.state() == cp.RunnerState.Paused  # після Reset чекаємо на «Продовжити»
    assert wait_for(lambda: win.panel._balance.value() == 50)  # повзунок повернувся до початкового


def test_error_banner_and_reset_recovers(window, monkeypatch) -> None:
    monkeypatch.setenv("COLONY_DEBUG_FAIL_AT_TICK", "10")
    win = window()
    win.on_primary()
    assert wait_for(lambda: win.runner.state() == cp.RunnerState.Error)
    assert wait_for(lambda: not win.banner.isHidden())
    assert "debug" in win.banner.text()
    assert not win.panel._primary.isEnabled()
    assert win.panel._reset.isEnabled()

    win.on_reset()
    assert wait_for(lambda: win.banner.isHidden())
    assert win.runner.state() == cp.RunnerState.Paused


def test_close_stops_the_runner(window) -> None:
    win = window()
    win.on_primary()
    assert wait_for(lambda: win.runner.latest_snapshot().tick >= 5)
    win.close()
    assert win.runner.state() == cp.RunnerState.Stopped
    win.close()  # повторне закриття безпечне


def test_many_agents_window_stays_responsive(window) -> None:
    win = window("--agents", "1200", "--hunger-rate", "0.05")
    win.on_primary()
    assert wait_for(lambda: win.runner.latest_snapshot().tick >= 10, timeout=20)
    started = time.monotonic()
    QTest.qWait(200)
    assert win.view.last_paint_ms < 50
    assert time.monotonic() - started < 1.0
    assert win.runner.latest_snapshot().stats.alive_agents >= 1000


def test_command_while_paused_shows_neutral_queue_message(window) -> None:
    win = window("--agents", "1", "--tps", "4")
    win.on_primary()
    assert wait_for(lambda: win.runner.latest_snapshot().tick >= 1)
    win.on_primary()  # Пауза
    assert wait_for(lambda: win.runner.state() == cp.RunnerState.Paused)
    click_cell(win, FOOD_CELL)
    assert "у черзі" in win.status.text() and "після «Продовжити»" in win.status.text()
    assert FOOD_CELL not in win._directives  # маркерів без підтвердження зі знімка немає
    win.on_primary()  # Продовжити
    assert wait_for(lambda: FOOD_CELL in win._directives)
    assert "у черзі" not in win.status.text()


def test_sidebar_and_status_fit_at_1280x720(window) -> None:
    win = window()
    win.resize(1280, 720)
    QTest.qWait(50)
    assert win.scroll.verticalScrollBar().maximum() == 0  # нічого не обрізано, прокрутка не потрібна
    assert win.status.height() >= 40
