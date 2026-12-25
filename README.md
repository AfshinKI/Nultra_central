# Nultra personal remote

This is a separate application for a Nultra v2 board with an STM32WB05KZ. It controls switches running the private Nultra 1.5.0 shared-password firmware. The public 1.5.1 pairing flow is incompatible.

## Use

Allow two seconds after inserting the battery. Use quick taps with less than 400 ms between them. The remote waits for the tap sequence to finish before acting. A third tap or holding the second tap cancels the sequence. Release a held button before starting again.

| Taps | Action |
| --- | --- |
| 1 | Turn all visible switches OFF |
| 2 | Turn all visible switches ON |
| Hold for 2 seconds | Show the remote's AA level. Bluetooth stays off. |

The battery indicator uses the original Nultra AA curve. One red blink means below 25%, two orange means 25–49%, three green means 50–74%, four green means 75–99%, and five green means 100%. A long red light indicates an ADC error. The battery estimate uses PB4 (VINM3) and the 2.4 V range with 16-sample averaging. It requires an actual AA cell. Debugger power alone supplies the 3.3 V rail.

### Light commands

1. Scan passively for 2.6 seconds. Keep the latest valid relay state per address and type. Check the legacy Nultra name, battery digits, manufacturer data and embedded address. Discover all compatible switches in range without assuming a fixed count.
2. Skip switches already advertising the requested state. Use the WB05 high-power +8 dBm setting for connections. Discover the two characteristic UUIDs, send the password, write the absolute target, then read back the relay. A first connection requests a larger ATT MTU for faster discovery. Retries use the default MTU and vary the connection interval to give a failed link another chance.
3. Rescan for 1.6 seconds between passes. Give late arrivals priority over retries. If a switch reports the wrong state after a successful write, retry it. A switch reporting the target after a lost response needs no further write.
4. Limit each switch to one attempt per pass and four attempts overall, across up to six scans. A 29-second limit covers all BLE work. If a link cannot close after two bounded waits, the remote aborts. An independent watchdog backs up the software deadline.
5. Green requires a follow-up scan with no new addresses and every switch seen during this action advertising the target in that scan. Red means incomplete verification, including a missed switch, an empty scan or exceeding the 32-switch capacity. Reset clears the stack and watchdog and returns the board to button-only sleep.

Only advertising switches participate. A switch missed throughout the action, including one busy with a phone, is invisible to the remote. Green cannot confirm a physical relay contact or a switch never heard. Repeat the same command to retry a partial result.

## Hardware and privacy

The v2 schematic and fabrication pad list connect S1 to U1 pin 10 (PA9, active low). The STM32 power controller wakes from DEEPSTOP on PA9. The release edge is used when a button is held. Both slow clocks are disabled in idle. PB5 stays high to disable EEPROM power. PB3, PB2 and PB1 stay low to disable the local relay. No I²C transactions are needed. The remote uses the board's existing PA0 and PA8 indicator LEDs. The ST stack can still use internal flash for its own identity.

### Checking standby current

Measure in series with the AA cell with ST-LINK disconnected. Wait five seconds after inserting the cell or after the indicator goes dark. Include enough current range for startup and radio bursts. The entire board includes the boost converter, relay driver and EEPROM supply switch. Their leakage and conversion losses contribute to the battery reading. The firmware holds U2 in sleep using PB3. U2's supply pins are hardwired to VCC. Q1 cuts the EEPROM supply. PB4 and the EEPROM data lines use analog mode with no internal pulls. Only PA9 is armed for idle wake-up. The [STM32WB05 datasheet](https://www.st.com/resource/en/datasheet/stm32wb05kz.pdf) describes DEEPSTOP and reset-only Shutdown in section 3.10.

If idle draw stays high, check PB5 near VCC and U3 pin 4 near ground, then check PB3 and both relay inputs near ground. Compare the battery reading with the current on the 3.3 V rail if it can be isolated. The MCU's datasheet current alone cannot predict board current.

### Privacy

The original protocol accepts the command password without requiring an encrypted link. Matching advertisements and UUIDs identify candidates but do not authenticate devices. Use only in your own installation. Keep the entire build and backup directories private. The remote image contains the shared password.

## Build and check

Run from this directory with Python 3.8+, GNU Arm Embedded GCC with newlib and a native C compiler. The build uses the adjacent private Firmware/BLE_Peripheral_Lite tree for ST libraries, startup, clock and board support, and the password initializer. It leaves that project unchanged. Use --sdk to point at the same project elsewhere. Keep this dependency available when moving the remote to its own repository.

```sh
mkdir -p build
cc -std=c11 -Wall -Wextra -Werror -Isrc tests/vote.c src/vote.c -o build/test-vote
./build/test-vote
cc -std=c11 -Wall -Wextra -Werror -Isrc tests/input.c src/input.c -o build/test-input
./build/test-input
python3 build.py
```

The remote image is `build/remote/nultra-central.hex`. The original linker script places a 3 KiB stack at the top of RAM, so the region usage summary reports 100% RAM even with free space below the stack. Inspect the ELF section sizes to see that gap.

For a bench test, `python3 build.py --probe` creates a different image in `build/probe/`. It starts on reset, checks the local battery, reads every detected relay without sending a password or command, and stays awake to expose the counters in `trace` over SWD. Reinstall the remote image after testing. Use `arm-none-eabi-nm` on the matching ELF to locate `trace`. The fields are in `src/remote.h`.

## Program or restore the spare

Select the intended probe by serial number if more than one is attached. SWD may be inaccessible in DEEPSTOP. For a normal SWD connection, attach during the 1.2-second power-on window or while the board is active. Use the saved full flash backup only on the original spare.

```sh
STM32_Programmer_CLI -c port=SWD freq=1000 mode=NORMAL reset=SWrst -w build/remote/nultra-central.hex -v -rst
```

The previous low-power build with triple-tap battery status is saved as `private/three-tap-remote.hex`. The one-tap majority version is saved as `private/majority-remote.hex`. Use the same program command with that image to return to majority control.

To roll back to the original switch firmware, verify the saved image first. This replaces the entire 192 KiB of MCU flash, including the BLE storage area.

```sh
(cd private && sha256sum -c original.sha256) &&
STM32_Programmer_CLI -c port=SWD freq=1000 mode=NORMAL reset=SWrst -w private/original.bin 0x10040000 -v -rst
```
