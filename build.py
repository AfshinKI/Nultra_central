"""Cross-build the remote with only the low-level pieces of the local WB05 project."""
import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import shutil
import subprocess
import xml.etree.ElementTree as ET

here = Path(__file__).resolve().parent
os.chdir(here)
parser = argparse.ArgumentParser()
parser.add_argument("--sdk", type=Path, default=here.parent / "Firmware/BLE_Peripheral_Lite")
parser.add_argument("--probe", action="store_true", help="read-only BLE test on boot, no password")
args = parser.parse_args()
sdk = args.sdk.resolve()
ide = sdk / "STM32CubeIDE"
out = here / "build" / ("probe" if args.probe else "remote")
out.mkdir(parents=True, exist_ok=True)
cc = shutil.which("arm-none-eabi-gcc")
if not cc:
    cc = next(Path.home().glob("st/*/plugins/*gnu-tools*/tools/bin/arm-none-eabi-gcc"), None)
if not cc:
    raise SystemExit("Install GNU Arm Embedded GCC with newlib or STM32CubeIDE.")
arm = str(Path(cc).parent / "arm-none-eabi-")

if not args.probe:
    source = (sdk / "Core/Src/main.c").read_text()
    match = re.search(r"expected_password\[PASSWORD_SIZE\]\s*=\s*\{([^}]*)\}", source)
    password = re.findall(r"'([^'])'", match[1]) if match else []
    if len(password) != 8:
        raise SystemExit("Expected the original private Nultra 1.5.0 password initializer.")
    (out / "password.h").write_text("static uint8_t command_key[8] = {" +
                                    ",".join(str(ord(c)) for c in password) + "};\n")

compiler = ET.parse(ide / ".cproject").find(".//tool[@name='MCU/MPU GCC Compiler']")
includes = compiler.find(".//option[@valueType='includePath']")
defines = compiler.find(".//option[@valueType='definedSymbols']")
cpu = ["-mcpu=cortex-m0plus", "-mthumb", "-mfloat-abi=soft"]
flags = ["-Os", "-ffunction-sections", "-fdata-sections", "-std=gnu11", "-I" + str(out)]
flags += ["-D" + e.get("value") for e in defines if e.get("value") != "DEBUG"]
flags += ["-isystem" + str((ide / "Debug" / e.get("value")).resolve()) for e in includes]
if args.probe:
    flags += ["-DREAD_ONLY_PROBE"]
sources = sorted(Path("src").glob("*.c")) + list((ide / "Application").rglob("*.s"))
for link in ET.parse(ide / ".project").findall(".//linkedResources/link/locationURI"):
    uri = link.text
    if not uri.startswith("PARENT-1-PROJECT_LOC/") or not uri.endswith((".c", ".s")):
        continue
    path = uri.split("/", 1)[1]
    if path.startswith(("STM32_BLE/App/", "Drivers/BSP/", "System/Interfaces/", "Utilities/trace/")):
        continue
    if path.startswith("Core/") and Path(path).name not in ("system_stm32wb0x.c", "stm32wb0x_hal_msp.c"):
        continue
    if re.search(r"_hal_(i2c|tim|uart)", path):
        continue
    sources.append(sdk / path)

def compile_file(path):
    obj = out / (path.name + ".o")
    opts = ["-x", "assembler-with-cpp"] if path.suffix == ".s" else ["-include", "src/config.h"]
    if not path.is_absolute():
        opts += ["-Wall", "-Wextra", "-Werror"]
    subprocess.run([cc, *cpu, *flags, *opts, "-c", path, "-o", obj], check=True)
    return obj

assert len(set(p.name for p in sources)) == len(sources)
with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
    objects = list(pool.map(compile_file, sources))
stack = sdk / "Middlewares/ST/STM32_BLE"
elf = out / "nultra-central.elf"
subprocess.run([cc, *cpu, "-T", ide / "STM32WB05KZVX_FLASH.ld",
                "-Wl,--gc-sections,-z,noexecstack,--print-memory-usage", "-Wl,--start-group",
                *objects, stack / "stack/lib/stm32wb0x_ble_stack.a", stack / "cryptolib/libcrypto.a",
                "-lc", "-lm", "-lnosys", "-Wl,--end-group", "--specs=nano.specs",
                "--specs=nosys.specs", "-o", elf], check=True)
subprocess.run([arm+"objcopy", "-O", "ihex", elf, elf.with_suffix(".hex")], check=True)
print(elf.with_suffix(".hex"))
