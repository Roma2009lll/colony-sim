"""Перетворення «піксель вікна ↔ клітинка» — чиста арифметика, без Qt."""

import pytest

from colony_ui.geometry import MARGIN, cell_at, cell_origin, fit_layout

SIZES = [(1280, 800), (900, 640), (480, 360), (333, 777), (2560, 1440)]
MAPS = [(32, 16), (54, 11), (5, 5), (7, 40), (1, 1)]


@pytest.mark.parametrize("width,height", SIZES)
@pytest.mark.parametrize("cols,rows", MAPS)
def test_every_pixel_of_every_cell_maps_back_to_that_cell(width, height, cols, rows) -> None:
    lay = fit_layout(width, height, cols, rows)
    for y in range(rows):
        for x in range(cols):
            px, py = cell_origin(lay, x, y)
            last = lay.cell - 1
            for dx, dy in ((0, 0), (last, 0), (0, last), (last, last), (lay.cell // 2, lay.cell // 2)):
                assert cell_at(lay, px + dx, py + dy) == (x, y)


@pytest.mark.parametrize("width,height", SIZES)
@pytest.mark.parametrize("cols,rows", MAPS)
def test_clicks_outside_the_map_give_none(width, height, cols, rows) -> None:
    lay = fit_layout(width, height, cols, rows)
    right = lay.left + lay.cell * cols
    bottom = lay.top + lay.cell * rows
    mid_x, mid_y = lay.left + 1, lay.top + 1
    assert cell_at(lay, lay.left - 1, mid_y) is None
    assert cell_at(lay, mid_x, lay.top - 1) is None
    assert cell_at(lay, right, mid_y) is None
    assert cell_at(lay, mid_x, bottom) is None
    assert cell_at(lay, -50, -50) is None


@pytest.mark.parametrize("width,height", SIZES)
def test_layout_keeps_square_cells_fits_window_and_is_centered(width, height) -> None:
    lay = fit_layout(width, height, 32, 16)
    assert lay.cell * 32 <= width - 2 * MARGIN or lay.cell == 1
    assert lay.cell * 16 <= height - 2 * MARGIN or lay.cell == 1
    assert abs(lay.left - (width - lay.left - lay.cell * 32)) <= 1
    assert abs(lay.top - (height - lay.top - lay.cell * 16)) <= 1
    # Клітинка найбільша з можливих: ще на піксель більша вже не влізла б.
    bigger = lay.cell + 1
    assert bigger * 32 > width - 2 * MARGIN or bigger * 16 > height - 2 * MARGIN


def test_known_example() -> None:
    # Вікно 1000×600, карта 20×10: поля 14 -> клітинка min(972//20, 572//10) = 48.
    lay = fit_layout(1000, 600, 20, 10)
    assert (lay.cell, lay.left, lay.top) == (48, 20, 60)
    assert cell_at(lay, 20, 60) == (0, 0)
    assert cell_at(lay, 20 + 48 * 3 + 5, 60 + 48 * 2 + 5) == (3, 2)
    assert cell_at(lay, 20 + 48 * 20 - 1, 60 + 48 * 10 - 1) == (19, 9)
    assert cell_at(lay, 20 + 48 * 20, 60) is None


def test_tiny_window_does_not_crash() -> None:
    lay = fit_layout(10, 10, 32, 16)
    assert lay.cell == 1
    assert cell_at(lay, lay.left, lay.top) == (0, 0)
