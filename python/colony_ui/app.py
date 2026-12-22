"""Головне вікно й запуск GUI.

Схема проста: таймер Qt ~30 разів на секунду бере `runner.latest_snapshot()`
і оновлює віджети (модель «pull»: C++ потік ніколи не викликає Python).
Команди гравця йдуть у `runner.enqueue_command(...)`, а результат повертається
квитанціями в наступних знімках. Стан директив беремо лише зі знімка.
"""

import argparse
import os
import signal
import sys
import time
from collections import deque
from pathlib import Path

try:
    import colony_py as cp
except ImportError as exc:
    sys.exit(
        f"Не вдалося імпортувати colony_py: {exc}\n"
        "Зберіть модуль (cmake --preset dev) і запускайте тим самим Python, яким він зібраний; "
        "див. README, розділ «Запуск GUI»."
    )

from PySide6.QtCore import Qt, QTimer
from PySide6.QtGui import QKeySequence, QShortcut
from PySide6.QtWidgets import (
    QApplication,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QScrollArea,
    QVBoxLayout,
    QWidget,
)

from . import theme
from .panels import ControlPanel
from .world_view import WorldView

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_MAP = REPO_ROOT / "tests" / "data" / "maps" / "valid_colony.txt"
DEFAULT_AGENTS = 3  # як у colony_cli (SimulationConfig::initial_agents_)
POLL_MS = 33  # ~30 кадрів на секунду; при великих знімках інтервал росте (див. poll)
POLL_MAX_MS = 250
TPS_SLIDER_MAX = 200
SPEED_WINDOW_S = 1.0  # вікно для виміру фактичної швидкості


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="colony_ui", description="GUI симулятора колонії")
    parser.add_argument("--map", type=Path, default=DEFAULT_MAP, help="ASCII-карта (за замовчуванням valid_colony.txt)")
    parser.add_argument("--seed", type=int, default=0, help="зерно генератора (0)")
    parser.add_argument("--food-weight", type=int, choices=range(0, 101), metavar="0..100", help="початковий баланс їжа/деревина (50)")
    parser.add_argument("--tps", type=float, default=20.0, help="цільова швидкість, тактів на секунду (20)")
    parser.add_argument("--agents", type=int, default=DEFAULT_AGENTS, help=f"початкова кількість колоністів ({DEFAULT_AGENTS})")
    parser.add_argument("--hunger-rate", type=float, help="голод за такт (для стрес-тесту: менше значення — колоністи живуть довше)")
    parser.add_argument("--debug-fail-at-tick", type=int, help=argparse.SUPPRESS)  # штучна помилка для перевірки стану Error
    return parser.parse_args(argv)


def build_runner(opts: argparse.Namespace) -> "cp.Runner":
    """Те саме, що робить colony_cli: карта, колоністи на стартовій клітинці, конфіг."""
    if opts.debug_fail_at_tick is not None:
        os.environ["COLONY_DEBUG_FAIL_AT_TICK"] = str(opts.debug_fail_at_tick)
    world = cp.MapLoader.load_from_file(str(opts.map))
    config = cp.SimulationConfig()
    if opts.food_weight is not None:
        config.initial_food_weight = opts.food_weight
    if opts.hunger_rate is not None:
        config.hunger_rate = opts.hunger_rate
    agents = [cp.Agent(i, world.start_position()) for i in range(1, opts.agents + 1)]
    return cp.Runner(world, agents, opts.seed, config, opts.tps)


class MainWindow(QMainWindow):
    def __init__(self, runner: "cp.Runner", title: str, subtitle: str, tps_max: int = TPS_SLIDER_MAX) -> None:
        super().__init__()
        self.runner = runner
        self.setWindowTitle(f"Симулятор колонії — {title}")
        screen = self.screen().availableGeometry()  # типове вікно 1280×720, але не більше за екран
        self.resize(min(1280, screen.width() - 20), min(720, screen.height() - 60))

        # Що вже показано / отримано від ядра.
        self._run_id = 0
        self._shown = None  # (run_id, tick, стан) останнього оновленого кадру
        self._directives: dict[tuple[int, int], int] = {}  # клітинка -> id завдання (зі знімка)
        self._last_receipt_id = 0
        self._pending: dict[int, str] = {}  # id команди -> підпис, поки немає квитанції
        self._balance_cmd: int | None = None  # id останньої команди балансу без квитанції
        self._history: deque = deque(maxlen=3)  # (текст, прийнято?) останніх квитанцій
        self._speed: deque = deque()  # (час, такт) для фактичної швидкості

        self.view = WorldView()
        self.panel = ControlPanel(title, subtitle, max(tps_max, round(runner.ticks_per_second())))
        self.banner = QLabel()
        self.banner.setObjectName("Banner")
        self.banner.setWordWrap(True)
        self.banner.hide()
        self.status = QLabel()
        self.status.setObjectName("StatusLine")
        self.status.setTextFormat(Qt.RichText)
        self.status.setWordWrap(True)  # довгі повідомлення переносяться, а не розсувають вікно
        self.status.setFixedHeight(50)  # місце під два рядки, щоб карта не стрибала

        self.scroll = QScrollArea()  # на дуже малих екранах панель прокручується
        scroll = self.scroll
        scroll.setWidgetResizable(True)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        scroll.setWidget(self.panel)
        sidebar = QWidget()
        sidebar.setObjectName("Sidebar")
        sidebar.setFixedWidth(350)
        QVBoxLayout(sidebar).addWidget(scroll)
        sidebar.layout().setContentsMargins(0, 0, 0, 0)

        left = QVBoxLayout()
        left.setContentsMargins(0, 0, 0, 0)
        left.setSpacing(0)
        banner_box = QHBoxLayout()
        banner_box.setContentsMargins(14, 12, 14, 0)
        banner_box.addWidget(self.banner)
        left.addLayout(banner_box)
        left.addWidget(self.view, 1)
        left.addWidget(self.status)
        root = QWidget()
        root.setObjectName("Root")
        row = QHBoxLayout(root)
        row.setContentsMargins(0, 0, 0, 0)
        row.setSpacing(0)
        row.addLayout(left, 1)
        row.addWidget(sidebar)
        self.setCentralWidget(root)

        self.panel.primary_clicked.connect(self.on_primary)
        self.panel.reset_clicked.connect(self.on_reset)
        self.panel.balance_chosen.connect(self.on_balance)
        self.panel.tps_chosen.connect(self.on_tps)
        self.view.left_clicked.connect(self.on_left_click)
        self.view.right_clicked.connect(self.on_right_click)
        QShortcut(QKeySequence(Qt.Key_Space), self, activated=self.on_primary)
        QShortcut(QKeySequence(Qt.Key_R), self, activated=self.on_reset)

        self.panel.sync_tps(runner.ticks_per_second())
        self._timer = QTimer(self)
        self._timer.timeout.connect(self.poll)
        self._timer.start(POLL_MS)
        self.poll()

    # ---- опитування ядра ----
    def poll(self) -> None:
        state = self.runner.state().name
        snap = self.runner.latest_snapshot()
        key = (snap.run_id, snap.tick, state)
        if key == self._shown:  # нічого не змінилося (пауза, «порожні» такти таймера)
            return
        self._shown = key
        started = time.perf_counter()
        if snap.run_id != self._run_id:
            self._begin_run(snap)
        self._handle_receipts(snap)

        directives = [t for t in snap.tasks if t.priority == cp.TaskPriority.Directive]
        self._directives = {(t.target_cell.x, t.target_cell.y): t.id for t in directives}
        food, wood = cp.ResourceType.Food, cp.ResourceType.Wood
        kind = {food: "food", wood: "wood"}
        self.view.set_frame(
            # a.position читаємо один раз на колоніста: кожен доступ до атрибута коштує ~5 мкс
            [(p.x, p.y, a.hunger, kind.get(a.carrying_resource)) for a in snap.agents for p in (a.position,)],
            {(r.position.x, r.position.y): (kind[r.resource], r.amount) for r in snap.resource_tiles},
            {(t.target_cell.x, t.target_cell.y): t.claimed_by for t in directives},
        )
        self._update_panel(snap, state, len(directives))
        # Читання знімка з pybind11 коштує ~15 мс на 1000 колоністів. Щоб вікно
        # лишалося чутливим, опитуємо рідше: GUI-потік зайнятий не більше чверті часу.
        cost_ms = (time.perf_counter() - started) * 1000
        interval = min(POLL_MAX_MS, max(POLL_MS, round(cost_ms * 4)))
        if interval != self._timer.interval():
            self._timer.setInterval(interval)

    def _begin_run(self, snap) -> None:
        """Новий run_id (старт або Reset): забуваємо все старе, читаємо карту ще раз."""
        self._run_id = snap.run_id
        sm = self.runner.static_map()  # копії списків: читаємо раз на запуск, не щокадру
        cols, terrain = sm.width, sm.terrain
        walls = {(i % cols, i // cols) for i, t in enumerate(terrain) if t == cp.TerrainType.Wall}
        storage = {(c.x, c.y) for c in sm.storage_cells}
        self.view.set_static(sm.width, sm.height, walls, storage)
        self._pending.clear()
        self._history.clear()
        self._balance_cmd = None
        self._speed.clear()
        self.panel.sync_balance(snap.food_weight)
        self._render_status()

    def _handle_receipts(self, snap) -> None:
        for r in snap.recent_receipts:
            if r.command_id <= self._last_receipt_id:
                continue
            self._last_receipt_id = r.command_id
            label = self._pending.pop(r.command_id, f"Команда №{r.command_id}")
            if r.accepted:
                self._history.append((f"{label}: прийнято", True))
            else:
                self._history.append((f"{label}: {theme.reason_text(r.reason)}", False))
            if r.command_id == self._balance_cmd:
                self._balance_cmd = None
        self._render_status()

    def _update_panel(self, snap, state: str, directive_count: int) -> None:
        stats = snap.stats
        tps = self.runner.ticks_per_second()
        self.panel.set_state(state, snap.run_id)
        self.banner.setVisible(state == "Error")
        if state == "Error":
            self.banner.setText(
                f"Помилка симуляції: {self.runner.error_message()}. "
                "Натисніть «Скинути», щоб почати заново, або закрийте вікно."
            )
        if self._balance_cmd is None and not self.panel.balance_busy():
            self.panel.sync_balance(snap.food_weight)  # істина — знімок
        applied = f"у симуляції: Їжа {snap.food_weight} / Дер. {100 - snap.food_weight}"
        self.panel.set_balance_note(applied + (" (команда ще в черзі)" if self._balance_cmd else ""))
        fps = self.view.last_paint_ms
        rate = self._measure_speed(snap, state)
        self.panel.set_card("tick", snap.tick, f"факт {rate:.1f} т/с · кадр {fps:.1f} мс" if rate else f"кадр {fps:.1f} мс")
        self.panel.set_card("alive", stats.alive_agents)
        self.panel.set_card("born", stats.born_agents)
        self.panel.set_card("dead", stats.dead_agents)
        self.panel.set_card("stored_food", snap.stored_food)
        self.panel.set_card("stored_wood", snap.stored_wood)
        self.panel.set_card("food", stats.food_gathered)
        self.panel.set_card("wood", stats.wood_gathered)
        self.panel.set_card("directives", directive_count)
        self.panel.set_card("period", f"{1000 / tps:.0f} мс", f"ціль {tps:.0f} т/с")

    def _measure_speed(self, snap, state: str) -> float | None:
        """Фактична швидкість (тактів/с) за останню секунду; лише коли працює."""
        now = time.perf_counter()
        if state != "Running":
            self._speed.clear()
            return None
        self._speed.append((now, snap.tick))
        while len(self._speed) > 2 and now - self._speed[0][0] > SPEED_WINDOW_S:
            self._speed.popleft()
        (t0, k0), (t1, k1) = self._speed[0], self._speed[-1]
        return (k1 - k0) / (t1 - t0) if t1 > t0 else None

    # ---- дії гравця ----
    def on_primary(self) -> None:
        state = self.runner.state()
        if state == cp.RunnerState.Idle:
            self.runner.start()
        elif state == cp.RunnerState.Running:
            self.runner.pause()
        elif state == cp.RunnerState.Paused:
            self.runner.resume()

    def on_reset(self) -> None:
        was_running = self.runner.state() == cp.RunnerState.Running
        self.runner.reset()  # у стані Running ядро після Reset лишає Running
        if was_running:
            self.runner.pause()  # стаємо на паузу, щоб встигнути розставити директиви

    def on_balance(self, food_weight: int) -> None:
        self._balance_cmd = self._send(cp.SetBalance(food_weight), f"Баланс: Їжа {food_weight}")

    def on_tps(self, tps: int) -> None:
        self.runner.set_ticks_per_second(float(tps))

    def on_left_click(self, x: int, y: int) -> None:
        task_id = self._directives.get((x, y))
        if task_id is not None:  # повторний клік по директиві її скасовує
            self._send(cp.CancelTask(task_id), f"Скасувати ({x}, {y})")
        else:  # ядро саме вирішить, чи є тут ресурс; відмову покаже квитанція
            self._send(cp.MarkDirective(cp.Cell(x, y)), f"Позначити ({x}, {y})")

    def on_right_click(self, x: int, y: int) -> None:
        task_id = self._directives.get((x, y))
        if task_id is None:
            self._history.append((f"({x}, {y}): тут немає директиви для скасування", False))
            self._render_status()
        else:
            self._send(cp.CancelTask(task_id), f"Скасувати ({x}, {y})")

    def _send(self, command, label: str) -> int:
        command_id = self.runner.enqueue_command(command)
        self._pending[command_id] = label
        self._render_status()
        return command_id

    def _render_status(self) -> None:
        """Рядок статусу: що чекає на такт і результати останніх команд (нові — зліва)."""
        parts = []
        if self._pending:
            state = self.runner.state()
            when = {
                cp.RunnerState.Idle: "виконається після «Старт»",
                cp.RunnerState.Paused: "виконається після «Продовжити»",
            }.get(state, "чекає наступного такту")
            last = list(self._pending.values())[-1]
            parts.append(f"<span style='color:{theme.MUTED}'>… {last}: у черзі, {when}</span>")
        for text, ok in reversed(self._history):
            color = theme.OK if ok else theme.BAD
            mark = "✓" if ok else "✗"
            parts.append(f"<span style='color:{color}'>{mark} {text}</span>")
        self.status.setText("&nbsp;&nbsp;·&nbsp;&nbsp;".join(parts) or f"<span style='color:{theme.MUTED}'>Клацніть по ресурсу, щоб позначити директиву</span>")

    # ---- завершення ----
    def shutdown(self) -> None:
        """Зупиняє таймер і потік ядра; безпечно викликати кілька разів."""
        self._timer.stop()
        self.runner.stop()

    def closeEvent(self, event) -> None:
        self.shutdown()
        event.accept()


def main(argv: list[str] | None = None) -> int:
    opts = parse_args(argv)
    try:
        runner = build_runner(opts)
    except (ValueError, RuntimeError) as exc:
        print(f"Не вдалося завантажити карту {opts.map}: {exc}", file=sys.stderr)
        return 2
    app = QApplication.instance() or QApplication(sys.argv[:1])
    app.setStyleSheet(theme.STYLE)
    subtitle = f"{opts.map.name} · seed {opts.seed} · {opts.agents} колоністів"
    window = MainWindow(runner, opts.map.stem, subtitle)
    app.aboutToQuit.connect(window.shutdown)
    signal.signal(signal.SIGINT, lambda *_: app.quit())  # Ctrl+C у терміналі
    window.show()
    return app.exec()
