"""Права бічна панель: стан, кнопки, повзунки, картки статистики, легенда."""

from PySide6.QtCore import QRectF, Qt, QTimer, Signal
from PySide6.QtGui import QColor, QPainter, QPen
from PySide6.QtWidgets import (
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QSlider,
    QVBoxLayout,
    QWidget,
)

from . import theme

DEBOUNCE_MS = 150  # повзунок шле команду, коли користувач на мить зупинився


class StatCard(QFrame):
    """Закруглена картка: назва, велике число, необов'язковий дрібний підпис."""

    def __init__(self, title: str) -> None:
        super().__init__()
        self.setObjectName("Card")
        lay = QVBoxLayout(self)
        lay.setContentsMargins(12, 6, 12, 6)
        lay.setSpacing(0)
        self._value = QLabel("—")
        self._value.setObjectName("CardValue")
        self._sub = QLabel("")
        self._sub.setObjectName("CardSub")
        head = QLabel(title)
        head.setObjectName("CardTitle")
        for label in (head, self._value, self._sub):
            lay.addWidget(label)

    def set_value(self, value: str, sub: str = "") -> None:
        self._value.setText(value)
        self._sub.setText(sub)
        self._sub.setVisible(bool(sub))


class Swatch(QWidget):
    """Маленький значок легенди, намальований так само, як на карті."""

    def __init__(self, kind: str, color: str, ring: str | None = None) -> None:
        super().__init__()
        self.setFixedSize(18, 18)
        self._kind, self._color, self._ring = kind, QColor(color), ring

    def paintEvent(self, _event) -> None:
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing, True)
        box = QRectF(2, 2, 14, 14)
        if self._kind == "dashed":  # директива: тільки рамка
            p.setPen(QPen(self._color, 2, Qt.DashLine if self._ring == "dash" else Qt.SolidLine))
            p.drawRect(box.adjusted(1, 1, -1, -1))
            return
        p.setBrush(self._color)
        p.setPen(QPen(QColor(self._ring), 2.5) if self._ring else Qt.NoPen)
        if self._kind == "circle":
            p.drawEllipse(box.adjusted(2, 2, -2, -2) if self._ring else box)
        else:
            p.drawRoundedRect(box, 2, 2)


LEGEND = [  # (підпис, вид значка, колір, кільце)
    ("Стіна", "square", theme.WALL_LIGHT, None),
    ("Склад", "square", theme.STORAGE, None),
    ("Їжа", "circle", theme.FOOD, None),
    ("Деревина", "square", theme.WOOD, None),
    ("Колоніст", "circle", theme.AGENT, None),
    ("Голодний", "circle", theme.AGENT_HUNGRY, None),
    ("Несе їжу", "circle", theme.AGENT, theme.FOOD),
    ("Несе деревину", "circle", theme.AGENT, theme.WOOD),
    ("Директива вільна", "dashed", theme.DIRECTIVE_FREE, "dash"),
    ("Директива взята", "dashed", theme.DIRECTIVE_CLAIMED, "solid"),
]


class ControlPanel(QWidget):
    primary_clicked = Signal()
    reset_clicked = Signal()
    balance_chosen = Signal(int)  # слайдер балансу, після паузи в русі
    tps_chosen = Signal(int)

    def __init__(self, title: str, subtitle: str, tps_max: int) -> None:
        super().__init__()
        self.setObjectName("SidebarBody")
        root = QVBoxLayout(self)
        root.setContentsMargins(16, 14, 16, 14)
        root.setSpacing(5)

        name = QLabel(title)
        name.setObjectName("Title")
        sub = QLabel(subtitle)
        sub.setObjectName("Subtitle")
        sub.setWordWrap(True)
        root.addWidget(name)
        root.addWidget(sub)

        self._badge = QLabel()
        self._badge.setObjectName("Badge")
        self._run_id = QLabel()
        self._run_id.setObjectName("RunId")
        status_row = QHBoxLayout()
        status_row.addWidget(self._badge)
        status_row.addWidget(self._run_id)
        status_row.addStretch()
        root.addLayout(status_row)

        self._primary = QPushButton("Старт")
        self._primary.setObjectName("Primary")
        self._reset = QPushButton("Скинути")
        for button in (self._primary, self._reset):
            button.setFocusPolicy(Qt.NoFocus)  # Пробіл лишається гарячою клавішею вікна
        self._primary.clicked.connect(self.primary_clicked)
        self._reset.clicked.connect(self.reset_clicked)
        buttons = QHBoxLayout()
        buttons.addWidget(self._primary, 2)
        buttons.addWidget(self._reset, 1)
        root.addLayout(buttons)

        self._tps, self._tps_label = self._slider(1, tps_max, self.tps_chosen)
        self._balance, self._balance_label = self._slider(0, 100, self.balance_chosen)
        self._balance_note = QLabel("")
        self._balance_note.setObjectName("Hint")
        root.addWidget(self._section("Швидкість"))
        root.addLayout(self._slider_row(self._tps, self._tps_label))
        root.addWidget(self._section("Баланс: Їжа ↔ Деревина"))
        root.addLayout(self._slider_row(self._balance, self._balance_label))
        root.addWidget(self._balance_note)

        root.addWidget(self._section("Статистика"))
        grid = QGridLayout()
        grid.setSpacing(6)
        self._cards = {}
        # (ключ, назва, рядок, колонка, ширина) у сітці з 6 колонок
        cards = [
            ("tick", "Такт", 0, 0, 3),
            ("period", "Період такту", 0, 3, 3),
            ("alive", "Живі", 1, 0, 2),
            ("born", "Народжені", 1, 2, 2),
            ("dead", "Загиблі", 1, 4, 2),
            ("stored_food", "Запас їжі", 2, 0, 2),
            ("stored_wood", "Запас деревини", 2, 2, 2),
            ("directives", "Директиви", 2, 4, 2),
            ("food", "Видобуто їжі", 3, 0, 3),
            ("wood", "Видобуто деревини", 3, 3, 3),
        ]
        for key, text, row, col, span in cards:
            self._cards[key] = StatCard(text)
            grid.addWidget(self._cards[key], row, col, 1, span)
        self._cards["directives"].setToolTip("Активні директиви")
        root.addLayout(grid)

        root.addWidget(self._section("Легенда"))
        legend = QGridLayout()
        legend.setHorizontalSpacing(6)
        legend.setVerticalSpacing(2)
        for i, (text, kind, color, ring) in enumerate(LEGEND):
            row, col = i // 2, (i % 2) * 2
            legend.addWidget(Swatch(kind, color, ring), row, col)
            label = QLabel(text)
            label.setObjectName("Hint")
            legend.addWidget(label, row, col + 1)
        root.addLayout(legend)

        keys = QLabel(
            "ЛКМ — позначити ресурс\n"
            "ЛКМ по директиві / ПКМ — скасувати\n"
            "Пробіл — старт, пауза · R — скинути"
        )
        keys.setObjectName("Hint")
        root.addWidget(keys)
        root.addStretch()
        self._refresh_labels()

    # ---- побудова ----
    @staticmethod
    def _section(text: str) -> QLabel:
        label = QLabel(text.upper())
        label.setObjectName("SectionTitle")
        return label

    def _slider(self, low: int, high: int, signal: Signal):
        """Повзунок із відкладеною відправкою: поки користувач тягне, команд не шлемо."""
        slider = QSlider(Qt.Horizontal)
        slider.setRange(low, high)
        label = QLabel()
        timer = QTimer(self)
        timer.setSingleShot(True)
        timer.setInterval(DEBOUNCE_MS)
        timer.timeout.connect(lambda: signal.emit(slider.value()))
        slider.valueChanged.connect(lambda _: timer.start() if not self._syncing else None)
        slider.valueChanged.connect(self._refresh_labels)
        slider.debounce = timer
        return slider, label

    @staticmethod
    def _slider_row(slider: QSlider, label: QLabel) -> QHBoxLayout:
        label.setMinimumWidth(116)
        label.setAlignment(Qt.AlignRight | Qt.AlignVCenter)
        row = QHBoxLayout()
        row.addWidget(slider, 1)
        row.addWidget(label)
        return row

    _syncing = False  # true, поки значення ставить програма, а не користувач

    def _refresh_labels(self, _value=None) -> None:
        self._tps_label.setText(f"{self._tps.value()} т/с")
        food = self._balance.value()
        self._balance_label.setText(f"Їжа {food} / Дер. {100 - food}")

    # ---- синхронізація зі знімком ----
    def balance_busy(self) -> bool:
        """Користувач тягне повзунок або його значення ще не відправлене."""
        return self._balance.isSliderDown() or self._balance.debounce.isActive()

    def sync_balance(self, food_weight: int) -> None:
        self._syncing = True
        self._balance.setValue(food_weight)
        self._syncing = False

    def sync_tps(self, tps: float) -> None:
        self._syncing = True
        self._tps.setValue(round(tps))
        self._syncing = False

    def set_balance_note(self, text: str) -> None:
        self._balance_note.setText(text)

    def set_state(self, state: str, run_id: int) -> None:
        self._badge.setText(f"● {theme.STATE_LABELS[state]}")
        self._badge.setToolTip(state)
        self._badge.setStyleSheet(f"background: {theme.STATE_COLORS[state]};")
        self._run_id.setText(f"запуск №{run_id}")
        self._primary.setText(theme.PRIMARY_LABELS.get(state, "Старт"))
        self._primary.setEnabled(state in theme.PRIMARY_LABELS)
        self._reset.setEnabled(state != "Stopped")

    def set_card(self, key: str, value, sub: str = "") -> None:
        self._cards[key].set_value(str(value), sub)
