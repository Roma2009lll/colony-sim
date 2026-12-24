"""Поле світу: один віджет, що малює все через QPainter.

Віджет нічого не знає про ядро: `app.py` віддає йому прості структури
(кортежі, словники, множини), а він малює їх і повідомляє про кліки.
"""

import time

from PySide6.QtCore import QPointF, QRectF, Qt, Signal
from PySide6.QtGui import (
    QColor,
    QFontMetrics,
    QLinearGradient,
    QPainter,
    QPainterPath,
    QPen,
    QPixmap,
    QRadialGradient,
)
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


# Розмір фігурки (у частках клітинки): один колоніст / колоніст у слоті 2–4.
_SINGLE = 0.86
_SLOT = 0.5
_MIN_SPRITE = 12  # менші фігурки не читаються: тоді чіткий квадратний «пікселик»
_DETAIL = 20  # від цього розміру додаємо градієнти й відблиски


def draw_cargo_badge(p: QPainter, cx: float, cy: float, r: float, kind: str, detail: bool) -> None:
    """Значок вантажу: ягода або торець колоди, зі світлим ободком для контрасту.
    Малюється і на спрайті колоніста, і в легенді, тож вигляд скрізь однаковий."""
    lw = max(1.0, r * 0.28)
    halo = r + lw * 0.9
    p.setPen(Qt.NoPen)
    p.setBrush(QColor(theme.BADGE_HALO))
    p.drawEllipse(QRectF(cx - halo, cy - halo, 2 * halo, 2 * halo))
    disc = QRectF(cx - r, cy - r, 2 * r, 2 * r)
    if kind == "food":
        if detail:  # листочок над ягодою
            p.setBrush(QColor(theme.LEAF))
            p.drawEllipse(QRectF(cx + r * 0.05, cy - r * 1.7, r * 0.95, r * 0.6))
        p.setPen(QPen(QColor(theme.FOOD_DARK), lw))
        p.setBrush(QColor(theme.FOOD))
        p.drawEllipse(disc)
        if detail:  # відблиск
            p.setPen(Qt.NoPen)
            p.setBrush(QColor(255, 255, 255, 150))
            p.drawEllipse(QRectF(cx - r * 0.6, cy - r * 0.65, r * 0.5, r * 0.45))
    else:
        p.setPen(QPen(QColor(theme.WOOD_BARK), lw))
        p.setBrush(QColor(theme.WOOD))
        p.drawEllipse(disc)
        if detail:  # торець: світла серцевина й річне кільце
            p.setPen(QPen(QColor(theme.WOOD_BARK), max(0.8, lw * 0.7)))
            p.setBrush(QColor(theme.WOOD_END))
            p.drawEllipse(QRectF(cx - r * 0.62, cy - r * 0.62, r * 1.24, r * 1.24))
            p.setBrush(Qt.NoBrush)
            p.drawEllipse(QRectF(cx - r * 0.3, cy - r * 0.3, r * 0.6, r * 0.6))


def colonist_pixmap(size: int, hungry: bool, cargo: str | None, dpr: float = 1.0) -> QPixmap:
    """Фігурка колоніста (пішак): тінь, корпус із заокругленими плечима, голова, тонкий
    контур і блік. Вид спереду, симетричний: напрямку руху в знімку немає. Вантаж
    («food»/«wood») тримає збоку значок. Результат кешується викликачем за ключем
    (розмір, голодний, вантаж, dpr), тому тут можна не економити."""
    pm = QPixmap(round(size * dpr), round(size * dpr))
    pm.setDevicePixelRatio(dpr)
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    p.setRenderHint(QPainter.Antialiasing, True)
    s = float(size)
    detail = size >= _DETAIL
    base = QColor(theme.AGENT_HUNGRY if hungry else theme.AGENT)
    p.setPen(Qt.NoPen)
    p.setBrush(QColor(0, 0, 0, 120))  # тінь під ногами
    p.drawEllipse(QRectF(s * 0.16, s * 0.82, s * 0.68, s * 0.14))
    outline = QPen(QColor(theme.AGENT_OUTLINE), max(1.0, s * 0.05), Qt.SolidLine, Qt.RoundCap, Qt.RoundJoin)
    body = QPainterPath()
    body.moveTo(s * 0.17, s * 0.86)
    body.cubicTo(s * 0.17, s * 0.63, s * 0.29, s * 0.50, s * 0.50, s * 0.50)
    body.cubicTo(s * 0.71, s * 0.50, s * 0.83, s * 0.63, s * 0.83, s * 0.86)
    body.closeSubpath()
    p.setPen(outline)
    if detail:
        shade = QLinearGradient(0, s * 0.50, 0, s * 0.86)
        shade.setColorAt(0, base.lighter(118))
        shade.setColorAt(1, base.darker(112))
        p.setBrush(shade)
    else:
        p.setBrush(base)
    p.drawPath(body)
    hr = s * 0.19
    head = QRectF(s * 0.5 - hr, s * 0.31 - hr, 2 * hr, 2 * hr)
    if detail:
        glow = QRadialGradient(QPointF(s * 0.43, s * 0.24), hr * 1.5)
        glow.setColorAt(0, base.lighter(145))
        glow.setColorAt(1, base)
        p.setBrush(glow)
    else:
        p.setBrush(base.lighter(112))
    p.drawEllipse(head)
    if detail:  # блік на голові й світла смужка на плечі
        p.setPen(Qt.NoPen)
        p.setBrush(QColor(255, 255, 255, 140))
        p.drawEllipse(QRectF(s * 0.39, s * 0.21, s * 0.10, s * 0.065))
        rim = QPainterPath()
        rim.moveTo(s * 0.27, s * 0.74)
        rim.cubicTo(s * 0.27, s * 0.64, s * 0.32, s * 0.58, s * 0.40, s * 0.56)
        p.setPen(QPen(QColor(255, 255, 255, 90), max(1.0, s * 0.035), Qt.SolidLine, Qt.RoundCap))
        p.setBrush(Qt.NoBrush)
        p.drawPath(rim)
    if cargo:
        draw_cargo_badge(p, s * 0.75, s * 0.66, s * 0.17, cargo, detail)
    p.end()
    return pm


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
        # Готові спрайти колоністів: (розмір, голодний, вантаж, dpr) -> QPixmap.
        self._sprites: dict = {}
        self._sprite_cell = 0
        self._dot_colors = {
            False: QColor(theme.AGENT),
            True: QColor(theme.AGENT_HUNGRY),
            "food": QColor(theme.FOOD),
            "wood": QColor(theme.WOOD),
            "edge": QColor(theme.AGENT_OUTLINE),
        }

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
        """Рамка, земля, сітка, склад і стіни не змінюються між тактами: малюємо їх
        один раз у pixmap і перемальовуємо лише при зміні розміру вікна."""
        dpr = self.devicePixelRatioF()
        key = (self.width(), self.height(), dpr)
        if self._background is not None and self._background_key == key:
            return self._background
        pm = QPixmap(round(self.width() * dpr), round(self.height() * dpr))
        pm.setDevicePixelRatio(dpr)
        pm.fill(QColor(theme.MAP_BG))
        p = QPainter(pm)
        p.setRenderHint(QPainter.Antialiasing, True)
        c = lay.cell
        left, top = cell_origin(lay, 0, 0)
        w, h = c * lay.cols, c * lay.rows
        pad = 7  # «планшет» з тонкою рамкою навколо карти
        p.setPen(QPen(QColor(theme.FRAME_BORDER), 1))
        p.setBrush(QColor(theme.FRAME))
        p.drawRoundedRect(QRectF(left - pad + 0.5, top - pad + 0.5, w + 2 * pad - 1, h + 2 * pad - 1), 8, 8)
        p.fillRect(left, top, w, h, QColor(theme.GROUND))
        p.setPen(QPen(QColor(theme.GRID), 1))
        p.setRenderHint(QPainter.Antialiasing, False)  # чіткі лінії сітки
        for i in range(lay.cols + 1):
            p.drawLine(left + i * c, top, left + i * c, top + h)
        for j in range(lay.rows + 1):
            p.drawLine(left, top + j * c, left + w, top + j * c)
        p.setRenderHint(QPainter.Antialiasing, True)
        for x, y in self._storage:
            self._paint_storage(p, *cell_origin(lay, x, y), c)
        p.setRenderHint(QPainter.Antialiasing, False)
        for x, y in self._walls:
            self._paint_wall(p, *cell_origin(lay, x, y), c)
        p.end()
        self._background, self._background_key = pm, key
        return pm

    @staticmethod
    def _paint_wall(p: QPainter, px: int, py: int, c: int) -> None:
        """Однаковий блок на кожній клітинці: світла грань зверху й зліва,
        темна знизу й справа, тонкий шов по периметру."""
        p.fillRect(px, py, c, c, QColor(theme.WALL))
        if c >= 8:
            b = max(1, c // 9)
            light, dark = QColor(theme.WALL_LIGHT), QColor(theme.WALL_DARK)
            p.fillRect(px, py, c, b, light)
            p.fillRect(px, py, b, c, light)
            p.fillRect(px, py + c - b, c, b, dark)
            p.fillRect(px + c - b, py, b, c, dark)
        p.setPen(QPen(QColor(theme.WALL_SEAM), 1))
        p.setBrush(Qt.NoBrush)
        p.drawRect(px, py, c - 1, c - 1)

    @staticmethod
    def _paint_storage(p: QPainter, px: int, py: int, c: int) -> None:
        """Склад: ящик із дошками на м'якій блакитній зоні."""
        zone = QColor(theme.STORAGE)
        zone.setAlpha(40)
        p.fillRect(px, py, c, c, zone)
        if c < 8:
            return
        m = max(2.0, c / 8)
        crate = QRectF(px + m, py + m, c - 2 * m, c - 2 * m)
        edge = QColor(theme.STORAGE_EDGE)
        p.setPen(QPen(edge, 1.3))
        p.setBrush(QColor(theme.STORAGE_FILL))
        p.drawRoundedRect(crate, c * 0.1, c * 0.1)
        p.setPen(QPen(edge, 1))
        for k in (1 / 3, 2 / 3):  # дошки
            y = crate.top() + crate.height() * k
            p.drawLine(QPointF(crate.left() + 1, y), QPointF(crate.right() - 1, y))
        mid = crate.center().x()
        p.drawLine(QPointF(mid, crate.top() + 1), QPointF(mid, crate.bottom() - 1))

    # ---- ресурси ----
    @staticmethod
    def _pile_size(amount: int) -> int:
        return 1 + (amount >= 4) + (amount >= 8)  # 1..3 ягоди залежно від кількості

    def _paint_resources(self, p: QPainter, lay: Layout) -> None:
        c = lay.cell
        for (x, y), (kind, amount) in self._resources.items():
            px, py = cell_origin(lay, x, y)
            if kind == "food":
                self._paint_food(p, px, py, c, amount)
            else:
                self._paint_wood(p, px, py, c, amount)

    def _paint_food(self, p: QPainter, px: int, py: int, c: int, amount: int) -> None:
        """Їжа: кластер із 1–3 ягід із листочком; розмір і кількість ростуть з amount."""
        share = min(1.0, amount / 10)
        r = c * (0.13 + 0.05 * share)
        cx, cy = px + c / 2, py + c / 2 + c * 0.05
        offsets = {1: [(0, 0.1)], 2: [(-0.95, 0.5), (0.95, 0.5)], 3: [(-1.0, 0.6), (1.0, 0.6), (0, -0.75)]}
        berries = [(cx + dx * r, cy + dy * r) for dx, dy in offsets[self._pile_size(amount)]]
        if c >= 10:  # листочок і стебло над кластером
            top_x, top_y = min(berries, key=lambda b: b[1])
            p.setPen(QPen(QColor(theme.FOOD_DARK), 1.2))
            p.drawLine(QPointF(top_x, top_y - r), QPointF(top_x + r * 0.3, top_y - r * 1.7))
            p.setPen(Qt.NoPen)
            p.setBrush(QColor(theme.LEAF))
            p.drawEllipse(QRectF(top_x + r * 0.2, top_y - r * 2.2, r * 1.1, r * 0.65))
        for bx, by in berries:
            p.setPen(QPen(QColor(theme.FOOD_DARK), 1))
            p.setBrush(QColor(theme.FOOD))
            p.drawEllipse(QRectF(bx - r, by - r, 2 * r, 2 * r))
            if c >= 12:  # відблиск
                p.setPen(Qt.NoPen)
                p.setBrush(QColor(255, 255, 255, 120))
                p.drawEllipse(QRectF(bx - r * 0.55, by - r * 0.6, r * 0.5, r * 0.5))

    def _paint_wood(self, p: QPainter, px: int, py: int, c: int, amount: int) -> None:
        """Деревина: 1–3 складені колоди (торці з кільцями); розмір росте з amount."""
        share = min(1.0, amount / 10)
        r = c * (0.15 + 0.06 * share)
        cx, cy = px + c / 2, py + c / 2
        offsets = {1: [(0, 0)], 2: [(-1.0, 0.1), (1.0, 0.1)], 3: [(-1.0, 0.65), (1.0, 0.65), (0, -0.95)]}
        for dx, dy in offsets[self._pile_size(amount)]:
            lx, ly = cx + dx * r, cy + dy * r
            p.setPen(QPen(QColor(theme.WOOD_BARK), 1))
            p.setBrush(QColor(theme.WOOD))
            p.drawEllipse(QRectF(lx - r, ly - r, 2 * r, 2 * r))
            if c >= 10:  # торець: світла серцевина й річне кільце
                p.setPen(QPen(QColor(theme.WOOD_BARK), 0.8))
                p.setBrush(QColor(theme.WOOD_END))
                p.drawEllipse(QRectF(lx - r * 0.62, ly - r * 0.62, r * 1.24, r * 1.24))
                p.setBrush(Qt.NoBrush)
                p.drawEllipse(QRectF(lx - r * 0.3, ly - r * 0.3, r * 0.6, r * 0.6))

    def _paint_corner_marker(self, p: QPainter, lay: Layout, x: int, y: int) -> None:
        """Колоніст стоїть на ресурсі й закриває його: лишаємо значок у куті клітинки."""
        kind, _ = self._resources[(x, y)]
        px, py = cell_origin(lay, x, y)
        r = max(2.5, lay.cell * 0.12)
        cx, cy = px + lay.cell - r - 1.5, py + r + 1.5
        p.setPen(QPen(QColor("#0b1017"), 1.5))
        p.setBrush(QColor(theme.FOOD if kind == "food" else theme.WOOD))
        p.drawEllipse(QRectF(cx - r, cy - r, 2 * r, 2 * r))

    def _paint_directives(self, p: QPainter, lay: Layout) -> None:
        """Вільна директива: бурштинова пунктирна рамка; взята: смарагдова суцільна
        із ледь помітною заливкою. Кутові «дужки» роблять обидві видимими на скриншотах."""
        c = lay.cell
        arm = max(3.0, c * 0.3)
        for (x, y), claimed_by in self._directives.items():
            px, py = cell_origin(lay, x, y)
            rect = QRectF(px + 1.5, py + 1.5, c - 3, c - 3)
            if claimed_by is None:
                color = QColor(theme.DIRECTIVE_FREE)
                p.setBrush(Qt.NoBrush)
                p.setPen(QPen(color, 1.6, Qt.DashLine))
                corner = QPen(color, 3)
            else:
                color = QColor(theme.DIRECTIVE_CLAIMED)
                p.setBrush(QColor(color.red(), color.green(), color.blue(), 40))
                p.setPen(QPen(color, 2.2))
                corner = QPen(color, 3.6)
            p.drawRect(rect)
            p.setPen(corner)
            p.setBrush(Qt.NoBrush)
            for sx, sy in ((1, 1), (-1, 1), (1, -1), (-1, -1)):
                corner_x = rect.left() if sx > 0 else rect.right()
                corner_y = rect.top() if sy > 0 else rect.bottom()
                p.drawPolyline([QPointF(corner_x + sx * arm, corner_y), QPointF(corner_x, corner_y), QPointF(corner_x, corner_y + sy * arm)])

    # ---- колоністи ----
    def _sprite(self, size: int, hungry: bool, cargo: str | None, dpr: float) -> QPixmap:
        key = (size, hungry, cargo, dpr)
        pm = self._sprites.get(key)
        if pm is None:
            pm = self._sprites[key] = colonist_pixmap(size, hungry, cargo, dpr)
        return pm

    def _paint_agents(self, p: QPainter, lay: Layout) -> None:
        """LOD: 1 колоніст — велика фігурка; 2–4 — менші в слотах клітинки; >4 — капсула
        з лічильником; на дуже дрібних клітинках — чіткі квадратні «пікселики»."""
        c = lay.cell
        dpr = self.devicePixelRatioF()
        if self._sprite_cell != c:  # розмір клітинки змінився: старі спрайти не потрібні
            self._sprites.clear()
            self._sprite_cell = c
        alert = theme.HUNGER_ALERT
        single, slot = max(1, round(c * _SINGLE)), max(1, round(c * _SLOT))
        groups: dict = {}
        for x, y, hunger, cargo in self._agents:
            groups.setdefault((x, y), []).append((hunger, cargo))
        for (x, y), members in groups.items():
            px, py = cell_origin(lay, x, y)
            cx, cy = px + c / 2, py + c / 2
            n = len(members)
            if n > 4:  # купа колоністів: капсула з лічильником
                self._paint_stack(p, cx, cy, c, members)
            else:
                size = single if n == 1 else slot
                half = size / 2
                for (dx, dy), (hunger, cargo) in zip(_OFFSETS[n], members):
                    left, top = round(cx + dx * c - half), round(cy + dy * c - half)
                    if size >= _MIN_SPRITE:
                        p.drawPixmap(left, top, self._sprite(size, hunger >= alert, cargo, dpr))
                    else:
                        self._paint_dot(p, left, top, size, hunger >= alert, cargo)
            if (x, y) in self._resources:
                self._paint_corner_marker(p, lay, x, y)

    def _paint_dot(self, p: QPainter, left: int, top: int, size: int, hungry: bool, cargo: str | None) -> None:
        """Фолбек для дрібних клітинок: квадрат без згладжування (не «мильний»),
        темна рамка 1 px, вантаж — яскравий піксель-куток."""
        d = max(2, round(size * 0.7))
        left, top = left + (size - d) // 2, top + (size - d) // 2
        colors = self._dot_colors
        p.fillRect(left - 1, top - 1, d + 2, d + 2, colors["edge"])
        p.fillRect(left, top, d, d, colors[hungry])
        if cargo:
            k = max(2, d // 2)
            p.fillRect(left + d - k, top + d - k, k, k, colors[cargo])

    def _paint_stack(self, p: QPainter, cx: float, cy: float, c: int, members: list) -> None:
        """Купа: заокруглена капсула в кольорах колоністів, ширина якої підганяється під число."""
        hungry = max(h for h, _ in members) >= theme.HUNGER_ALERT
        base = QColor(theme.AGENT_HUNGRY if hungry else theme.AGENT)
        outline = QColor(theme.AGENT_OUTLINE)
        if c < 12:  # замалі клітинки: просто круг без тексту
            r = c * 0.42
            p.setPen(QPen(outline, 1.2))
            p.setBrush(base)
            p.drawEllipse(QRectF(cx - r, cy - r, 2 * r, 2 * r))
            return
        text = str(len(members))
        size = max(8, round(min(c * 0.42, 14) * {1: 1.0, 2: 1.0, 3: 0.9, 4: 0.8}.get(len(text), 0.7)))
        font = p.font()
        font.setPixelSize(size)
        font.setBold(True)
        p.setFont(font)
        pad = max(4.0, size * 0.55)
        width = QFontMetrics(font).horizontalAdvance(text) + 2 * pad
        height = size * 1.55
        box = QRectF(cx - width / 2, cy - height / 2, width, height)
        p.setPen(Qt.NoPen)  # м'яка тінь під капсулою, як під фігурками
        p.setBrush(QColor(0, 0, 0, 90))
        p.drawRoundedRect(box.translated(0, height * 0.12), height / 2, height / 2)
        shade = QLinearGradient(0, box.top(), 0, box.bottom())
        shade.setColorAt(0, base.lighter(118))
        shade.setColorAt(1, base.darker(108))
        p.setPen(QPen(outline, 1.2))
        p.setBrush(shade)
        p.drawRoundedRect(box, height / 2, height / 2)
        p.setPen(outline)
        p.drawText(box, Qt.AlignCenter, text)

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
