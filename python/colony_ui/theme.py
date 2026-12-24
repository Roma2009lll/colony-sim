"""Кольори, тексти й стилі. Усі підписи інтерфейсу українською зібрані тут."""

# --- палітра інтерфейсу ---
BG = "#0e131a"
PANEL = "#141b25"
CARD = "#1b2533"
BORDER = "#283446"
TEXT = "#e6edf3"
MUTED = "#8a98ab"
ACCENT = "#3b82f6"
OK = "#3fb950"
BAD = "#f85149"

# --- кольори карти (їх же використовує легенда) ---
MAP_BG = BG  # навколо карти той самий фон, що й у вікна
FRAME = "#111923"  # «планшет» під картою
FRAME_BORDER = "#2c3a4f"
GROUND = "#18212d"
GRID = "#202b3a"
WALL = "#3f4d63"
WALL_LIGHT = "#5a6b85"
WALL_DARK = "#2a3547"
WALL_SEAM = "#1d2634"
STORAGE = "#3b82f6"
STORAGE_EDGE = "#6aa5f8"
STORAGE_FILL = "#2b4f8a"
FOOD = "#ff6b8a"
FOOD_DARK = "#b83a58"
LEAF = "#4ade80"
WOOD = "#d19a52"
WOOD_BARK = "#8a5a28"
WOOD_END = "#ecc58a"
AGENT = "#7dd3fc"
AGENT_HUNGRY = "#ef4444"
AGENT_OUTLINE = "#0b1017"  # тонкий темний контур фігурки й капсули
BADGE_HALO = "#f1f5f9"  # світлий ободок значка вантажу: видно і на синьому, і на червоному
HUNGER_ALERT = 50  # від цього голоду (шкала 0..100) колоніст малюється «голодним»
DIRECTIVE_FREE = "#fbbf24"
DIRECTIVE_CLAIMED = "#34d399"

STATE_LABELS = {
    "Idle": "Очікує",
    "Running": "Працює",
    "Paused": "Пауза",
    "Stopped": "Зупинено",
    "Error": "Помилка",
}
STATE_COLORS = {
    "Idle": "#6b7a90",
    "Running": OK,
    "Paused": "#d29922",
    "Stopped": "#8b949e",
    "Error": BAD,
}
# Підпис головної кнопки залежно від стану; для решти станів кнопка вимкнена.
PRIMARY_LABELS = {"Idle": "Старт", "Running": "Пауза", "Paused": "Продовжити"}

TERRAIN_LABELS = {"ground": "Земля", "wall": "Стіна", "storage": "Склад"}
RESOURCE_LABELS = {"food": "Їжа", "wood": "Деревина"}

REASONS = {
    "OutOfBounds": "клітинка поза картою",
    "NoResource": "немає ресурсу в клітинці",
    "DuplicateDirective": "директива тут уже є",
    "TaskNotFound": "такого завдання немає",
    "AlreadyTerminal": "завдання вже завершене",
    "InvalidBalance": "баланс має бути від 0 до 100",
    "NotDirective": "це звичайне завдання, а не директива",
}


def reason_text(reason: str) -> str:
    """Код відмови ядра -> людський текст (невідомий код показуємо як є)."""
    return REASONS.get(reason, reason)


STYLE = f"""
* {{ font-family: "Inter", "Segoe UI", "Noto Sans", "DejaVu Sans", sans-serif;
     font-size: 13px; color: {TEXT}; }}
QMainWindow, QWidget#Root {{ background: {BG}; }}
QScrollArea {{ background: transparent; border: none; }}
QScrollArea > QWidget, QWidget#SidebarBody {{ background: transparent; }}
QWidget#Sidebar {{ background: {PANEL}; border-left: 1px solid {BORDER}; }}
QToolTip {{ background: {CARD}; color: {TEXT}; border: 1px solid {BORDER}; }}

QLabel#Title {{ font-size: 22px; font-weight: 700; }}
QLabel#Subtitle, QLabel#Hint {{ color: {MUTED}; font-size: 12px; }}
QLabel#SectionTitle {{ color: {MUTED}; font-size: 11px; font-weight: 600;
                       letter-spacing: 1px; }}
QLabel#Badge {{ border-radius: 10px; padding: 3px 12px; font-weight: 600;
                background: #6b7a90; color: #0b0f14; }}
QLabel#RunId {{ color: {MUTED}; }}
QLabel#Banner {{ background: #3a1a1d; border: 1px solid {BAD}; border-radius: 8px;
                 padding: 8px 12px; color: #ffd7d5; }}
QLabel#StatusLine {{ background: {PANEL}; border-top: 1px solid {BORDER};
                     padding: 4px 14px; }}

QFrame#Card {{ background: {CARD}; border: 1px solid {BORDER}; border-radius: 10px; }}
QLabel#CardTitle {{ color: {MUTED}; font-size: 11px; }}
QLabel#CardValue {{ font-size: 19px; font-weight: 700; }}
QLabel#CardSub {{ color: {MUTED}; font-size: 11px; }}

QPushButton {{ background: #263346; border: 1px solid #33425a; border-radius: 8px;
               padding: 8px 14px; font-weight: 600; }}
QPushButton:hover {{ background: #2e3e55; }}
QPushButton:pressed {{ background: #1f2a3b; }}
QPushButton:disabled {{ background: #19212c; color: #5b6a7e; border-color: #222d3c; }}
QPushButton#Primary {{ background: {ACCENT}; border-color: #5b9bff; color: white; }}
QPushButton#Primary:hover {{ background: #5392ff; }}
QPushButton#Primary:disabled {{ background: #1f2f4d; color: #6f84a8; border-color: #26385a; }}

QSlider::groove:horizontal {{ height: 6px; background: #263346; border-radius: 3px; }}
QSlider::sub-page:horizontal {{ background: {ACCENT}; border-radius: 3px; }}
QSlider::handle:horizontal {{ width: 16px; height: 16px; margin: -5px 0;
                              border-radius: 8px; background: {TEXT}; }}
QSlider::handle:horizontal:hover {{ background: white; }}
QScrollBar:vertical {{ background: transparent; width: 8px; }}
QScrollBar::handle:vertical {{ background: #2e3b4f; border-radius: 4px; min-height: 24px; }}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {{ height: 0; }}
"""
