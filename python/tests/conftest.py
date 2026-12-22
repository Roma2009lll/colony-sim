import sys
from pathlib import Path

# Щоб `pytest` бачив і colony_py.so, і пакет colony_ui з теки python/.
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
