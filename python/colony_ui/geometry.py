"""Геометрія поля: розкладка клітинок у вікні та перетворення кліку в клітинку.

Тут немає Qt, лише арифметика, тому її перевіряє звичайний pytest.
Усі розміри цілі: сітка виходить чіткою, а той самий `Layout` і для
малювання, і для кліків, тож зсуву між ними бути не може.
"""

from dataclasses import dataclass

MARGIN = 14  # поля навколо карти, пікселів


@dataclass(frozen=True)
class Layout:
    cols: int
    rows: int
    cell: int  # сторона клітинки, пікселів
    left: int  # x лівого краю карти у вікні
    top: int  # y верхнього краю карти у вікні


def fit_layout(width: int, height: int, cols: int, rows: int) -> Layout:
    """Вписує карту cols×rows у вікно width×height зі збереженням пропорцій."""
    cell = max(1, min((width - 2 * MARGIN) // cols, (height - 2 * MARGIN) // rows))
    left = (width - cell * cols) // 2
    top = (height - cell * rows) // 2
    return Layout(cols, rows, cell, left, top)


def cell_at(layout: Layout, px: float, py: float) -> tuple[int, int] | None:
    """Піксель вікна -> (x, y) клітинки або None, якщо клік поза картою."""
    if px < layout.left or py < layout.top:
        return None
    x = int((px - layout.left) // layout.cell)
    y = int((py - layout.top) // layout.cell)
    if x >= layout.cols or y >= layout.rows:
        return None
    return x, y


def cell_origin(layout: Layout, x: int, y: int) -> tuple[int, int]:
    """Лівий верхній піксель клітинки (x, y)."""
    return layout.left + x * layout.cell, layout.top + y * layout.cell
