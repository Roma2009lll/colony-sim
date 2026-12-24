"""Фігурки колоністів, значки вантажу й легенда (QT_QPA_PLATFORM=offscreen).

Ядро тут не потрібне: `WorldView` отримує прості кортежі, ми рендеримо його в
зображення (`grab`) і дивимось на кольори пікселів. Пропускається без PySide6.
"""

import os
import statistics

import pytest

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
pytest.importorskip("PySide6")

from PySide6.QtGui import QColor  # noqa: E402
from PySide6.QtWidgets import QApplication  # noqa: E402

from colony_ui import theme  # noqa: E402
from colony_ui.geometry import cell_origin, fit_layout  # noqa: E402
from colony_ui.panels import LEGEND, Swatch  # noqa: E402
from colony_ui.world_view import _OFFSETS, _SINGLE, _SLOT, WorldView, colonist_pixmap  # noqa: E402

GROUND = QColor(theme.GROUND)


@pytest.fixture(scope="session")
def qapp():
    app = QApplication.instance() or QApplication([])
    app.setStyleSheet(theme.STYLE)
    return app


def make_view(qapp, cols, rows, width, height, agents, resources=None, directives=None) -> WorldView:
    view = WorldView()
    view.setMinimumSize(0, 0)
    view.resize(width, height)
    view.set_static(cols, rows, set(), set())
    view.set_frame(agents, resources or {}, directives or {})
    return view


def layout_of(view: WorldView):
    return fit_layout(view.width(), view.height(), view._cols, view._rows)


def color_at(img, x: float, y: float) -> QColor:
    return QColor(img.pixelColor(int(x), int(y)))


def is_blue(c: QColor) -> bool:
    return c.blue() > c.red() + 40


def is_red(c: QColor) -> bool:
    return c.red() > c.blue() + 60


def body_point(lay, cell, dx, dy, size):
    """Точка всередині корпусу фігурки, що стоїть у слоті (dx, dy) клітинки."""
    px, py = cell_origin(lay, *cell)
    cx, cy = px + lay.cell / 2, py + lay.cell / 2
    half = size / 2
    left, top = round(cx + dx * lay.cell - half), round(cy + dy * lay.cell - half)
    return left + size * 0.5, top + size * 0.72


# ---- окремий спрайт ----


@pytest.mark.parametrize("dpr", [1.0, 2.0])
@pytest.mark.parametrize("hungry", [False, True])
@pytest.mark.parametrize("size", [12, 16, 20, 28, 48])
def test_sprite_has_transparent_corners_and_state_color(qapp, size, hungry, dpr) -> None:
    pm = colonist_pixmap(size, hungry, None, dpr)
    assert pm.width() == pm.height() == round(size * dpr)
    assert pm.devicePixelRatio() == dpr
    img = pm.toImage()
    last = pm.width() - 1
    for x, y in ((0, 0), (last, 0)):
        assert img.pixelColor(x, y).alpha() == 0
    body = color_at(img, pm.width() * 0.5, pm.height() * 0.72)
    assert body.alpha() == 255
    assert (is_red(body) if hungry else is_blue(body)), body.name()


@pytest.mark.parametrize("size", [12, 20, 40])
@pytest.mark.parametrize("cargo", ["food", "wood"])
def test_cargo_badge_is_visible_and_matches_resource(qapp, size, cargo) -> None:
    with_cargo = colonist_pixmap(size, False, cargo, 1.0).toImage()
    without = colonist_pixmap(size, False, None, 1.0).toImage()
    spot = (size * 0.75, size * 0.66)
    badge, plain = color_at(with_cargo, *spot), color_at(without, *spot)
    assert badge != plain
    if cargo == "food":
        assert badge.red() > 200 and badge.green() < 170, badge.name()
    else:
        assert badge.red() > badge.blue() + 40 and badge.blue() < 160, badge.name()


def test_hungry_colonist_with_cargo_keeps_both_signals(qapp) -> None:
    img = colonist_pixmap(32, True, "food", 1.0).toImage()
    assert is_red(color_at(img, 32 * 0.4, 32 * 0.72))  # червоний корпус
    badge = color_at(img, 32 * 0.75, 32 * 0.66)  # і ягода з ободком
    assert badge.red() > 200 and badge.green() < 170


# ---- віджет карти ----


@pytest.mark.parametrize("hunger,check", [(10, is_blue), (80, is_red)])
def test_single_colonist_uses_full_figure_and_hunger_color(qapp, hunger, check) -> None:
    view = make_view(qapp, 12, 6, 700, 380, [(3, 2, hunger, None)])
    lay = layout_of(view)
    size = round(lay.cell * _SINGLE)
    x, y = body_point(lay, (3, 2), 0, 0, size)
    assert check(color_at(view.grab().toImage(), x, y))


@pytest.mark.parametrize("n", [2, 3, 4])
def test_two_to_four_colonists_get_separate_slots(qapp, n) -> None:
    agents = [(4, 3, 80 if i % 2 else 10, None) for i in range(n)]
    view = make_view(qapp, 12, 6, 700, 380, agents)
    lay = layout_of(view)
    size = round(lay.cell * _SLOT)
    img = view.grab().toImage()
    for i, (dx, dy) in enumerate(_OFFSETS[n]):
        x, y = body_point(lay, (4, 3), dx, dy, size)
        assert (is_red if i % 2 else is_blue)(color_at(img, x, y)), (n, i)


@pytest.mark.parametrize("cargo", ["food", "wood"])
def test_carried_resource_shows_badge_on_the_map(qapp, cargo) -> None:
    view = make_view(qapp, 12, 6, 700, 380, [(3, 2, 10, cargo)])
    lay = layout_of(view)
    size = round(lay.cell * _SINGLE)
    px, py = cell_origin(lay, 3, 2)
    left, top = round(px + lay.cell / 2 - size / 2), round(py + lay.cell / 2 - size / 2)
    badge = color_at(view.grab().toImage(), left + size * 0.75, top + size * 0.66)
    if cargo == "food":
        assert badge.red() > 200 and badge.green() < 170
    else:
        assert badge.red() > badge.blue() + 40


@pytest.mark.parametrize("count", [5, 12, 188, 1188])
def test_big_stack_capsule_fits_its_number(qapp, count) -> None:
    """Червона капсула (голодні): цифри всередині, не впираються в краї навіть для 3–4 цифр."""
    view = make_view(qapp, 12, 6, 700, 380, [(5, 2, 80, None)] * count)
    lay = layout_of(view)
    img = view.grab().toImage()
    px, py = cell_origin(lay, 5, 2)

    def red_fill(c: QColor) -> bool:
        return is_red(c) and c.red() > 170

    def dark(c: QColor) -> bool:
        return c.red() < 60 and c.green() < 60 and c.blue() < 70

    cy = int(py + lay.cell / 2)
    assert any(red_fill(color_at(img, x, cy)) for x in range(px, px + lay.cell)), "капсули не видно"

    # По кожному рядку: темні пікселі всередині червоного проміжку — це цифри
    # (контур капсули лежить зовні від крайніх червоних пікселів рядка).
    glyph_rows, margins = 0, []
    for y in range(py, py + lay.cell):
        xs = [x for x in range(px - lay.cell, px + 2 * lay.cell) if red_fill(color_at(img, x, y))]
        if not xs:
            continue
        lo, hi = min(xs), max(xs)
        ink = [x for x in range(lo + 1, hi) if dark(color_at(img, x, y))]
        if ink:
            glyph_rows += 1
            margins.append(min(min(ink) - lo, hi - max(ink)))
    assert glyph_rows >= 5, "цифр не видно"  # у 4-цифрового числа шрифт найдрібніший
    assert min(margins) >= 2, margins


def test_corner_marker_stays_when_colonist_stands_on_resource(qapp) -> None:
    view = make_view(qapp, 12, 6, 700, 380, [(4, 3, 10, None)], resources={(4, 3): ("food", 9)})
    lay = layout_of(view)
    px, py = cell_origin(lay, 4, 3)
    r = max(2.5, lay.cell * 0.12)
    marker = color_at(view.grab().toImage(), px + lay.cell - r - 1.5, py + r + 1.5)
    assert marker.red() > 200 and marker.green() < 170


@pytest.mark.parametrize("hunger,expected", [(10, theme.AGENT), (80, theme.AGENT_HUNGRY)])
def test_tiny_cells_fall_back_to_crisp_squares(qapp, hunger, expected) -> None:
    view = make_view(qapp, 50, 20, 600, 300, [(10, 5, hunger, None)])
    lay = layout_of(view)
    assert round(lay.cell * _SINGLE) < 12  # справді дрібна клітинка
    px, py = cell_origin(lay, 10, 5)
    # Центр квадрата має точний колір без згладжування («мильного» рендеру).
    assert color_at(view.grab().toImage(), px + lay.cell // 2, py + lay.cell // 2) == QColor(expected)


def test_tiny_cells_show_cargo_pixel_and_small_groups(qapp) -> None:
    agents = [(10, 5, 10, "food"), (11, 5, 10, None), (11, 5, 80, "wood"), (12, 5, 10, None)] + [(13, 5, 10, None)] * 6
    view = make_view(qapp, 50, 20, 600, 300, agents)
    lay = layout_of(view)
    img = view.grab().toImage()
    px, py = cell_origin(lay, 10, 5)
    food = QColor(theme.FOOD)
    assert any(
        QColor(img.pixelColor(x, y)) == food for x in range(px, px + lay.cell) for y in range(py, py + lay.cell)
    )
    assert view.last_paint_ms > 0


def test_sprites_are_cached_and_dropped_when_cell_size_changes(qapp) -> None:
    view = make_view(qapp, 12, 6, 700, 380, [(3, 2, 10, None), (4, 2, 80, "food")])
    view.grab()
    first = dict(view._sprites)
    assert len(first) == 2  # «спокійний» і «голодний з ягодою»
    view.grab()
    assert all(view._sprites[k] is pm for k, pm in first.items())  # не перебудовуються щокадру
    view.resize(560, 320)
    view.grab()
    assert set(view._sprites) != set(first) and len(view._sprites) == 2  # старий розмір викинуто


def test_stress_1500_colonists_paint_stays_fast(qapp) -> None:
    agents = [(i % 40, (i // 40) % 20, (i * 7) % 100, (None, "food", "wood")[i % 3]) for i in range(1500)]
    view = make_view(qapp, 40, 20, 930, 658, agents)
    times = []
    for _ in range(20):
        view.grab()
        times.append(view.last_paint_ms)
    assert statistics.median(times[5:]) < 15, times


# ---- легенда ----


@pytest.mark.parametrize("entry", [e for e in LEGEND if e[1] == "pawn"], ids=lambda e: e[0])
def test_legend_pawns_match_the_map_figures(qapp, entry) -> None:
    text, kind, color, cargo = entry
    swatch = Swatch(kind, color, cargo)
    img = swatch.grab().toImage()
    size = Swatch.SIZE
    body = color_at(img, size * 0.5, size * 0.72)
    assert (is_red if color == theme.AGENT_HUNGRY else is_blue)(body), text
    badge = color_at(img, size * 0.75, size * 0.66)
    if cargo == "food":
        assert badge.red() > 200 and badge.green() < 170, text
    elif cargo == "wood":
        assert badge.red() > badge.blue() + 40, text


@pytest.mark.parametrize("entry", [e for e in LEGEND if e[1] == "cargo"], ids=lambda e: e[0])
def test_legend_resources_use_the_same_icons(qapp, entry) -> None:
    text, kind, color, cargo = entry
    c = color_at(Swatch(kind, color, cargo).grab().toImage(), Swatch.SIZE * 0.5, Swatch.SIZE * 0.5 + 1)
    if cargo == "food":
        assert c.red() > 200 and c.green() < 170
    else:
        assert c.red() > c.blue() + 40
