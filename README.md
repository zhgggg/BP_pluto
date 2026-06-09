# BP Pluto

ADALM-Pluto SDR POCSAG transmitter for a Motorola ADVISOR / 大顾问中文寻呼机.

Project defaults:

- Pager address: `0103858`
- RF frequency: `150.725 MHz`
- POCSAG rate: `1200 bps`
- Function bits: `3`

## Build

With libiio:

```bash
cmake -S . -B build
cmake --build build
```

Dry-run only, no libiio required:

```bash
cmake -S . -B build-dry -DBP_PLUTO_NO_LIBIIO=ON
cmake --build build-dry
```

## Use

Check conversion and POCSAG codewords without transmitting:

```bash
./build/pluto_pocsag_tx --dry-run --message "民航CAAC局"
```

Transmit with defaults:

```bash
./build/pluto_pocsag_tx --message "民航CAAC局"
```

Transmit with explicit parameters:

```bash
./build/pluto_pocsag_tx \
  --uri ip:192.168.2.1 \
  --freq 150725000 \
  --capcode 0103858 \
  --baud 1200 \
  --function 3 \
  --repeat 1 \
  --gain -30 \
  --message "测试Hello"
```

For direct USB connection, use `--uri usb:`. On this machine `iio_info -s`
reports the connected Pluto as `usb:1.3.5`.

See [docs/daguwen_user_manual.md](docs/daguwen_user_manual.md) for the complete Chinese user manual.

> Only transmit where you are authorized to do so. Start with low gain, shielding, a dummy load, and/or attenuation during tests.
