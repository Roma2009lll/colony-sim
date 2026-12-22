"""Поле світу: один віджет, що малює все через QPainter.

Віджет нічого не знає про ядро: `app.py` віддає йому прості структури
(кортежі, словники, множини), а він малює їх і повідомляє про кліки.
"""

import time

from PySide6.QtCore import QRectF, Qt, Signal
from PySide6.QtGui import QBrush, QColor, QFontMetrics, QPainter, QPen, QPixmap
from PySide6.QtWidgets import QWidget

from . import theme
from .geometry import Layout, cell_at, cell_origin, fit_layout

# Зміщення (у частках клітинки) для 1–4 колоністів в одній клітинці.
_OFFSETS = {
    1: [(0.0, 0.0)],
    2: [(-0.2, 0.0), (0.2, 0.0)],
    3: [(-0.2, 0.15), (0.2, 0.15), (0.0, -0.2)],
    4: [(-0.2, -0.2), (0.2, -0.2), (-0.2, 0.2), (0.2, 0.2)],
}


def _mix(a: str, b: str, t: float) -> QColor:
    """Колір між a і b (t = 0..1)."""
    ca, cb = QColor(a), QColor(b)
    return QColor(
        round(ca.red() + (cb.red() - ca.red()) * t),
        round(ca.green() + (cb.green() - ca.green()) * t),
        round(ca.blue() + (cb.blue() - ca.blue()) * t),
    )


class WorldView(QWidget):
    left_clicked = Signal(int, int)  # x, y клітинки
    right_clicked = Signal(int, int)

    def __init__(self) -> None:
        super().__init__()
        self.setMouseTracking(True)
        self.setMinimumSize(480, 360)
        self.last_paint_ms = 0.0
        self._cols = self._rows = 0
        self._walls: set[tuple[int, int]] = set()
        self._storage: set[tuple[int, int]] = set()
        self._background: QPixmap | None = None  # кеш нерухомого шару
        self._background_key = None
        # Кадр: agents = [(x, y, hunger 0..100, "food"/"wood"/None)],
        # resources = {(x, y): ("food"/"wood", кількість)},
        # directives = {(x, y): id колоніста, що взяв директиву, або None}
        self._agents: list = []
        self._resources: dict = {}
        self._directives: dict = {}
        self._hover: tuple[int, int] | None = None

    # ---- дані від app.py ----
    def set_static(self, cols, rows, walls, storage) -> None:
        self._cols, self._rows = cols, rows
        self._walls, self._storage = walls, storage
        self._background = None
        self._hover = None
        self.set_frame([], {}, {})

    def set_frame(self, agents, resources, directives) -> None:
        self._agents, self._resources, self._directives = agents, resources, directives
        self.update()

    # ---- геометрія ----
    def _layout(self) -> Layout | None:
        if self._cols == 0:
            return None
        return fit_layout(self.width(), self.height(), self._cols, self._rows)

    def _cell_under(self, event) -> tuple[int, int] | None:
        lay = self._layout()
        pos = event.position()
        return cell_at(lay, pos.x(), pos.y()) if lay else None

    # ---- миша ----
    def mouseMoveEvent(self, event) -> None:
        cell = self._cell_under(event)
        if cell != self._hover:
            self._hover = cell
            self.setCursor(Qt.PointingHandCursor if cell else Qt.ArrowCursor)
            self.update()

    def leaveEvent(self, event) -> None:
        self._hover = None
        self.update()

    def mousePressEvent(self, event) -> None:
        cell = self._cell_under(event)
        if cell is None:
            return
        if event.button() == Qt.LeftButton:
            self.left_clicked.emit(*cell)
        elif event.button() == Qt.RightButton:
            self.right_clicked.emit(*cell)

    # ---- малювання ----
    def paintEvent(self, _event) -> None:
        started = time.perf_counter()
        p = QPainter(self)
        p.fillRect(self.rect(), QColor(theme.MAP_BG))
        lay = self._layout()
        if lay is None:
            p.setPen(QColor(theme.MUTED))
            p.drawText(self.rect(), Qt.AlignCenter, "Завантаження карти…")
            return
        p.drawPixmap(0, 0, self._background_for(lay))
        p.setRenderHint(QPainter.Antialiasing, True)
        self._paint_resources(p, lay)
        self._paint_directives(p, lay)
        self._paint_agents(p, lay)
        if self._hover:
            self._paint_hover(p, lay)
        p.end()
        self.last_paint_ms = (time.perf_counter() - started) * 1000

    def _background_for(self, lay: Layout) -> QPixmap:
        """Земля, сітка, стіни й склад не змінюються між тактами: малюємо їх
        один раз у pixmap і перемальовуємо лише при зміні розміру вікна."""
        dpr = self.devicePixelRatioF()
        key = (self.width(), self.height(), dpr)
        if self._background is not None and self._background_key == key:
            return self._background
        pm = QPixmap(round(self.width() * dpr), round(self.height() * dpr))
        pm.setDevicePixelRatio(dpr)
        pm.fill(QColor(theme.MAP_BG))
        p = QPainter(pm)
        c = lay.cell
        left, top = cell_origin(lay, 0, 0)
        p.fillRect(left, top, c * lay.cols, c * lay.rows, QColor(theme.GROUND))
        p.setPen(QPen(QColor(theme.GRID), 1))
        for i in range(lay.cols + 1):
            p.drawLine(left + i * c, top, left + i * c, top + lay.rows * c)
        for j in range(lay.rows + 1):
            p.drawLine(left, top + j * c, left + lay.cols * c, top + j * c)
        for x, y in self._storage:
            self._paint_storage(p, *cell_origin(lay, x, y), c)
        for x, y in self._walls:
            self._paint_wall(p, *cell_origin(lay, x, y), c)
        p.end()
        self._background, self._background_key = pm, key
        return pm

    @staticmethod
    def _paint_wall(p: QPainter, px: int, py: int, c: int) -> None:
        p.fillRect(px, py, c, c, QColor(theme.WALL))
        if c >= 10:  # світла верхня й темна нижня грані дають об'єм
            bevel = max(2, c // 8)
            p.fillRect(px, py, c, bevel, QColor(theme.WALL_LIGHT))
            p.fillRect(px, py + c - bevel, c, bevel, QColor(theme.WALL_DARK))

    @staticmethod
    def _paint_storage(p: QPainter, px: int, py: int, c: int) -> None:
        zone = QColor(theme.STORAGE)
        zone.setAlpha(70)
        p.fillRect(px, py, c, c, zone)
        p.fillRect(px, py, c, c, QBrush(QColor(theme.STORAGE), Qt.BDiagPattern))
        p.setPen(QPen(QColor(theme.STORAGE), 1))
        p.setBrush(Qt.NoBrush)
        p.drawRect(px, py, c - 1, c - 1)

    def _paint_resources(self, p: QPainter, lay: Layout) -> None:
        c = lay.cell
        p.setPen(Qt.NoPen)
        for (x, y), (kind, amount) in self._resources.items():
            px, py = cell_origin(lay, x, y)
            share = min(1.0, amount / 10)  # розмір значка росте з кількістю
            if kind == "food":
                r = c * (0.14 + 0.26 * share)
                p.setBrush(QColor(theme.FOOD))
                p.drawEllipse(QRectF(px + c / 2 - r, py + c / 2 - r, 2 * r, 2 * r))
            else:
                side = c * (0.28 + 0.44 * share)
                p.setBrush(QColor(theme.WOOD))
                p.drawRoundedRect(
                    QRectF(px + (c - side) / 2, py + (c - side) / 2, side, side),
                    c * 0.08,
                    c * 0.08,
                )

    def _paint_directives(self, p: QPainter, lay: Layout) -> None:
        c = lay.cell
        p.setBrush(Qt.NoBrush)
        for (x, y), claimed_by in self._directives.items():
            px, py = cell_origin(lay, x, y)
            if claimed_by is None:  # вільна: жовта пунктирна рамка
                pen = QPen(QColor(theme.DIRECTIVE_FREE), 2, Qt.DashLine)
            else:  # взята колоністом: зелена суцільна
                pen = QPen(QColor(theme.DIRECTIVE_CLAIMED), 3)
            p.setPen(pen)
            p.drawRect(QRectF(px + 1.5, py + 1.5, c - 3, c - 3))

    def _paint_agents(self, p: QPainter, lay: Layout) -> None:
        c = lay.cell
        groups: dict = {}
        for x, y, hunger, cargo in self._agents:
            groups.setdefault((x, y), []).append((hunger, cargo))
        for (x, y), members in groups.items():
            px, py = cell_origin(lay, x, y)
            cx, cy = px + c / 2, py + c / 2
            if len(members) > 4:  # купа колоністів: один круг із лічильником
                self._paint_stack(p, cx, cy, c, members)
                continue
            r = c * (0.3 if len(members) == 1 else 0.19)
            for (dx, dy), (hunger, cargo) in zip(_OFFSETS[len(members)], members):
                self._paint_agent(p, cx + dx * c, cy + dy * c, r, hunger, cargo)

    @staticmethod
    def _paint_agent(p, cx, cy, r, hunger, cargo) -> None:
        # Тільки візуалізація: чим вищий голод (шкала 0..100), тим червонішим колоніст.
        fill = _mix(theme.AGENT, theme.AGENT_HUNGRY, max(0.0, (hunger - 50) / 50))
        ring = {"food": theme.FOOD, "wood": theme.WOOD}.get(cargo)
        p.setBrush(fill)
        p.setPen(QPen(QColor(ring), max(2.0, r * 0.35)) if ring else QPen(QColor("#0b1017"), 1))
        p.drawEllipse(QRectF(cx - r, cy - r, 2 * r, 2 * r))

    @staticmethod
    def _paint_stack(p, cx, cy, c, members) -> None:
        worst = max(h for h, _ in members)
        r = c * 0.42
        p.setBrush(_mix(theme.AGENT, theme.AGENT_HUNGRY, max(0.0, (worst - 50) / 50)))
        p.setPen(QPen(QColor("#0b1017"), 1))
        p.drawEllipse(QRectF(cx - r, cy - r, 2 * r, 2 * r))
        if c >= 14:
            n = len(members)
            text = str(n) if n < 1000 else f"{n / 1000:.1f}k"
            font = p.font()
            font.setPixelSize(max(7, int(min(c * 0.4, 2 * r * 1.6 / len(text)))))
            font.setBold(True)
            p.setFont(font)
            p.setPen(QColor("#0b1017"))
            p.drawText(QRectF(cx - r, cy - r, 2 * r, 2 * r), Qt.AlignCenter, text)

    def _paint_hover(self, p: QPainter, lay: Layout) -> None:
        x, y = self._hover
        px, py = cell_origin(lay, x, y)
        p.setBrush(QColor(255, 255, 255, 28))
        p.setPen(QPen(QColor(255, 255, 255, 170), 1.5))
        p.drawRect(px, py, lay.cell - 1, lay.cell - 1)
        # Підказка в куті: координата, тип клітинки, ресурс, директива.
        terrain = "wall" if (x, y) in self._walls else "storage" if (x, y) in self._storage else "ground"
        parts = [f"({x}, {y})", theme.TERRAIN_LABELS[terrain]]
        if (x, y) in self._resources:
            kind, amount = self._resources[(x, y)]
            parts.append(f"{theme.RESOURCE_LABELS[kind]}: {amount}")
        if (x, y) in self._directives:
            taken = self._directives[(x, y)]
            parts.append("директива: вільна" if taken is None else f"директива: взяв колоніст №{taken}")
        text = "  ·  ".join(parts)
        metrics = QFontMetrics(p.font())
        box = QRectF(10, self.height() - 34, metrics.horizontalAdvance(text) + 24, 26)
        p.setPen(QPen(QColor(theme.BORDER), 1))
        p.setBrush(QColor(20, 27, 37, 235))
        p.drawRoundedRect(box, 7, 7)
        p.setPen(QColor(theme.TEXT))
        p.drawText(box, Qt.AlignCenter, text)
