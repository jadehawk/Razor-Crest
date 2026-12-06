"""Exercise the real Dessen VM on a Metalio-sized desktop test panel."""
import ast
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

APP = Path(__file__).resolve().parent
DESSEN = APP.parents[1] / "dessen"
SDK = APP.parents[1] / "freeink-sdk"
BUILD = APP / "build"
source = (DESSEN / "host/main.cpp").read_text()
needle = "screen.width = 800, screen.height = 480;"
assert source.count(needle) == 1
source = source.replace(needle, """screen.width = 684; screen.height = 1216;
  if (getenv("DESSEN_TEST_METALIO_LOGICAL")) { screen.width = 456; screen.height = 811; }
  if (getenv("DESSEN_TEST_METALIO_LANDSCAPE")) {
    screen.width = 1216; screen.height = 684;
  }""")

with tempfile.TemporaryDirectory(prefix="readstats-metalio-") as directory:
    directory = Path(directory)
    cpp = directory / "host.cpp"
    host = directory / "host"
    cpp.write_text(source)
    subprocess.run([
        "c++", "-std=c++17", "-O2", "-Ivm", "-Isdk", "-Ifreeink", "-Ihost",
        "-I" + str(SDK / "libs/ui/FreeInkUI/include"), str(cpp),
        "freeink/DessenFreeInk.cpp", "host/DesktopServices.cpp", "build/dessen_vm.o",
        "-lcrypto", "-o", str(host),
    ], cwd=DESSEN, check=True)
    root = directory / "sd"
    (root / "app").mkdir(parents=True)
    (root / ".crosspoint").mkdir()
    # Use the same synthetic pairing record as the existing dashboard fixture.
    fixture = ast.parse((APP / "test_fixture.py").read_text())
    def fixture_string(node):
        if isinstance(node, ast.Constant):
            return node.value
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
            return fixture_string(node.left) + fixture_string(node.right)
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Mult):
            return fixture_string(node.left) * fixture_string(node.right)
        raise ValueError("Unexpected token fixture expression")
    token_fixture = next(
        fixture_string(node.args[0]) for node in ast.walk(fixture)
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
        and node.func.attr == "write_text" and isinstance(node.func.value, ast.Name)
        and node.func.value.id == "token"
    )
    (root / ".crosspoint/reading-statistics-token.json").write_text(token_fixture)
    size_tool = Path.home() / ".platformio/tools/toolchain-riscv32-esp/bin/riscv32-esp-elf-size"
    sections = subprocess.check_output([str(size_tool), "-A", str(BUILD / "app.elf")], text=True)
    bss = next(line.split() for line in sections.splitlines() if line.startswith(".bss"))
    stack_start = int(bss[1]) + int(bss[2])
    env = dict(os.environ, DESSEN_FS_ROOT=str(root), DESSEN_TEST_TOUCH="1",
               DESSEN_TEST_ONE_BOOK="1", DESSEN_TEST_SERIES="1", DESSEN_TEST_STACK_START=str(stack_start))
    def run(keys=b"b", **extra):
        result = subprocess.run([str(host), str(BUILD / "app.bin")],
                                env=dict(env, **extra), input=keys,
                                capture_output=True, timeout=30)
        assert result.returncode == 0, result.stderr.decode()
        return result.stdout.decode(errors="replace"), result.stderr.decode()
    missing, _ = run()
    assert "Server Statistics" in missing and "Continue Reading" in missing, missing[-3000:]
    asset = root / "app/metalio-fonts.bin"
    shutil.copyfile(BUILD / "metalio-fonts.bin", asset)
    custom, stderr = run()
    assert "text " in missing
    assert "Server Statistics" not in custom and "Continue Reading" not in custom
    assert custom.count("bitmap ") > missing.count("bitmap ") + 70, custom[-3000:]
    # All individual bitmap operations remain within the portrait drawable area.
    for x,y,w,h in re.findall(r"(?m)^bitmap (\d+),(\d+) (\d+)x(\d+) src", custom):
        x,y,w,h=map(int,(x,y,w,h))
        assert x+w<=684 and y+h<=1216, (x,y,w,h)
    # Traverse every page and check that the actual VM stack guard survives.
    pages, _ = run(b"ddddddddb")
    assert pages.count("refresh") >= 5, pages[-2000:]
    landscape, _ = run(DESSEN_TEST_METALIO_LANDSCAPE="1")
    assert "Server Statistics" not in landscape
    logical, logical_stderr = run(DESSEN_TEST_METALIO_LOGICAL="1")
    assert "Server Statistics" not in logical and "Continue Reading" not in logical, logical[-3000:]
    assert logical.count("bitmap ") > 70
    for x,y,w,h in re.findall(r"(?m)^bitmap (\d+),(\d+) (\d+)x(\d+) src", logical):
        x,y,w,h=map(int,(x,y,w,h))
        assert x+w<=456 and y+h<=811, (x,y,w,h)
    asset.write_bytes(b"RSF1")
    corrupt, _ = run()
    assert "Server Statistics" in corrupt and "Continue Reading" in corrupt
    print("PASS: Metalio portrait, landscape, all-page navigation and missing/corrupt asset fallback")
    print(stderr.strip())
