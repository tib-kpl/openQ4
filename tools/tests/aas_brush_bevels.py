"""Run the production AAS bevel builder on synthetic brushes without game assets."""

from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def run(source: str) -> None:
    start = source.index("#define BRUSH_BEVEL_EPSILON")
    end = source.index("\n}", source.index("void idBrush::AddBevelsForAxialBox(", start)) + 2
    fixture = ROOT / "tools/tests/native/AasBrushBevelsTest.cpp"
    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / ".tmp") as tmp:
        folder = Path(tmp)
        (folder / "BrushBevels.inc").write_text(source[start:end], encoding="utf-8")
        exe = folder / "bevels.exe"
        subprocess.run([shutil.which("clang++") or "c++", "-std=c++17", "-I", str(folder),
                        str(fixture), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    run((ROOT / "src/tools/compilers/aas/Brush.cpp").read_text(encoding="utf-8"))
    print("AAS prism and sloped brush bevels passed")
