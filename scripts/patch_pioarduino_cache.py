import hashlib
import importlib.util
import sys
from pathlib import Path


COMPONENT_OPTIONS = ("custom_component_add", "custom_component_remove")


def cache_matches(requested, cached_request):
    return bool(requested.strip()) and requested.strip() == cached_request.strip()


def build_cache_request(requested, memory_fingerprint, component_options):
    # Component changes apply only while the core is rebuilt, so they are part of the key.
    if not requested.strip():
        return ""
    # One entry per line, as pioarduino parses these options.
    components = "".join(
        f"\n{name}=" + ",".join(line.strip() for line in value.splitlines() if line.strip())
        for name, value in component_options
        if value.strip()
    )
    return requested.strip() + memory_fingerprint + components


# Publish the cache key only after the hybrid build has copied its IDF libraries.
# A framework reinstall can remove any marker written before that point.
SDK_COPY_ANCHOR = '        print("*** Copied compiled %s IDF libraries to Arduino framework ***" % idf_variant)\n'
SDK_COPY_HOOK = (
    '        crosspoint_request = env.get("CROSSPOINT_SDK_CACHE_REQUEST", "")\n'
    '        if crosspoint_request:\n'
    '            request_path = Path(arduino_libs) / chip_variant / "sdkconfig.crosspoint"\n'
    '            request_path.write_text(crosspoint_request + "\\n", encoding="utf-8")\n'
)


def patch_sdk_copy(source):
    if SDK_COPY_ANCHOR + SDK_COPY_HOOK in source:
        return source
    if source.count(SDK_COPY_ANCHOR) != 1:
        raise RuntimeError("Unsupported pioarduino SDK copy hook")
    return source.replace(SDK_COPY_ANCHOR, SDK_COPY_ANCHOR + SDK_COPY_HOOK, 1)


if "--self-test" in sys.argv:
    assert cache_matches("CONFIG_A=y\nCONFIG_B=n", "CONFIG_A=y\nCONFIG_B=n")
    assert not cache_matches("CONFIG_A=y", "CONFIG_A=y\nCONFIG_B=n")
    def removing(value, requested="CONFIG_A=y"):
        return build_cache_request(requested, "fp", [("custom_component_remove", value)])

    assert removing("") == "CONFIG_A=yfp"
    assert removing("a/b", requested="") == ""
    assert removing("\n  a/b\n") == removing("a/b")
    assert removing("a/b") != removing("a/b\nc/d")
    assert removing("a/b\nc/d") != removing("a/b c/d")

    # The callback runs after the framework directory exists, before the child build.
    import tempfile
    import textwrap

    fixture = SDK_COPY_ANCHOR + '        child_rc = env.Execute(child_run_cmd)\n'
    patched = patch_sdk_copy(fixture)
    assert patch_sdk_copy(patched) == patched
    assert patched.index(SDK_COPY_HOOK) < patched.index("child_rc")
    with tempfile.TemporaryDirectory() as tmp:
        chip = Path(tmp) / "esp32c61"
        chip.mkdir()
        request_path = chip / "sdkconfig.crosspoint"
        scope = {"env": {}, "Path": Path, "arduino_libs": tmp, "chip_variant": chip.name}
        exec(textwrap.dedent(SDK_COPY_HOOK), scope)
        assert not request_path.exists()
        scope["env"]["CROSSPOINT_SDK_CACHE_REQUEST"] = removing("a/b")
        exec(textwrap.dedent(SDK_COPY_HOOK), scope)
        assert cache_matches(removing("a/b"), request_path.read_text(encoding="utf-8"))
        assert not cache_matches(removing("c/d"), request_path.read_text(encoding="utf-8"))
    raise SystemExit(0)


Import("env")  # noqa: F821 -- provided by PlatformIO

platform = env.PioPlatform()
builder = Path(platform.get_dir()) / "builder" / "frameworks" / "arduino.py"
source = builder.read_text(encoding="utf-8")
# The package already stores libraries per chip; only its cache-presence check is global.
old_check = '''flag_any_custom_sdkconfig = (FRAMEWORK_LIB_DIR is not None and 
                            exists(str(Path(FRAMEWORK_LIB_DIR) / "sdkconfig")))'''
new_check = '''flag_any_custom_sdkconfig = (
    FRAMEWORK_LIB_DIR is not None
    and exists(str(Path(FRAMEWORK_LIB_DIR) / chip_variant / "sdkconfig.orig"))
)'''

# pioarduino 55.03.39 removed trailing whitespace from the same expression.
if old_check not in source:
    old_check = old_check.replace("and \n", "and\n")

if old_check in source:
    builder.write_text(source.replace(old_check, new_check, 1), encoding="utf-8")
elif new_check not in source:
    raise RuntimeError("Unsupported pioarduino cache check")

requested = env.GetProjectOption("custom_sdkconfig", "")
board = env.BoardConfig()
mcu = board.get("build.mcu", "esp32")
chip_variant = board.get("build.chip_variant", "").lower() or mcu
component_spec = importlib.util.spec_from_file_location(
    "crosspoint_pio_components", builder.with_name("component_manager.py")
)
components = importlib.util.module_from_spec(component_spec)
component_spec.loader.exec_module(components)
fingerprint_fn = getattr(components, "board_memory_fingerprint", None)
memory_fingerprint = fingerprint_fn(env, board) if fingerprint_fn else ""
cache_request = build_cache_request(
    requested,
    memory_fingerprint,
    [(name, env.GetProjectOption(name, "")) for name in COMPONENT_OPTIONS],
)
if cache_request:
    idf_builder = builder.with_name("espidf.py")
    idf_source = idf_builder.read_text(encoding="utf-8")
    patched = patch_sdk_copy(idf_source)
    if patched != idf_source:
        idf_builder.write_text(patched, encoding="utf-8")
    env["CROSSPOINT_SDK_CACHE_REQUEST"] = cache_request

framework_libs = Path(platform.get_package_dir("framework-arduinoespressif32-libs"))
target_sdkconfig = framework_libs / chip_variant / "sdkconfig"
original_sdkconfig = framework_libs / chip_variant / "sdkconfig.orig"
request_file = framework_libs / chip_variant / "sdkconfig.crosspoint"

rebuild = bool(requested.strip())
if original_sdkconfig.is_file():
    cached_request = (
        request_file.read_text(encoding="utf-8") if request_file.is_file() else ""
    )
    if cache_matches(cache_request, cached_request):
        rebuild = False
        marker = "# TASMOTA__" + hashlib.md5(
            (requested.strip() + mcu + memory_fingerprint).encode("utf-8")
        ).hexdigest()[:16]
        defaults = Path(env.subst("$PROJECT_DIR")) / "sdkconfig.defaults"
        lines = (
            defaults.read_text(encoding="utf-8").splitlines()
            if defaults.exists()
            else []
        )
        if not lines or lines[0] != marker:
            defaults.write_text(
                "\n".join([marker, *lines[1:]]) + "\n", encoding="utf-8"
            )
            print(f"Restored cached Arduino framework for {mcu}")
    elif requested.strip():
        # Recompile only this chip from its original template after config changes.
        original_sdkconfig.replace(target_sdkconfig)
    # With no custom request, retain .orig so upstream reinstalls prebuilt archives.

if rebuild and not board.get("build.esp-idf.sdkconfig_path", ""):
    # Resolved Kconfig values override sdkconfig.defaults, even across SDK upgrades.
    # Only reset the generated file for this environment; explicit paths are user-owned.
    resolved = Path(env.subst("$PROJECT_DIR")) / f"sdkconfig.{env.subst('$PIOENV')}"
    if resolved.is_file() and "# Automatically generated file. DO NOT EDIT." in (
        resolved.read_text(encoding="utf-8").splitlines()[:5]
    ):
        resolved.unlink()
        print(f"Reset generated SDK configuration: {resolved.name}")

# Do not mark an interrupted or not-yet-built custom framework as reusable.
# The IDF copy hook publishes the marker before launching the Arduino child build.
if rebuild:
    request_file.unlink(missing_ok=True)
