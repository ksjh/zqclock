# Working on zqclock

Firmware for the BH3SAP GPSDO (STM32F103, 10 MHz OCXO), CMSIS headers and
own drivers, no vendor HAL. Hardware-independent code in `src/core` is
tested on the host; the firmware builds for 70 MHz (default) and 100 MHz.

## Build and test

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
for mhz in 70 100; do
  cmake -S test -B build-test-$mhz -DZQ_SYSCLK_MHZ=$mhz
  cmake --build build-test-$mhz && ctest --test-dir build-test-$mhz
done
python3 tools/zqclock_log.py --selftest
python3 tools/zqclock_flash_settings.py --selftest
python3 tools/check_docs.py build-test-70
```

Firmware changes are built with `-Wall -Wextra -Werror -Wpedantic` and
must stay free of warnings. Every change to `src/core` comes with host
tests; tests must pass for both system clocks.

## Keeping the documentation in step

The documentation is spread over Markdown files, header comments and the
docstrings of the tools, and files come and go. Do not work from a list of
files. Whenever something users can see or rely on changes (status
sentences and their keys, screens, menu labels, defaults, pins and pin
modes, the system clock, settings layout, receiver handling, build
options or file names), search all tracked files for every name, key,
label and number involved, e.g.

```sh
git grep -n -e 'EL=' -e 'Tau max' -e '70 MHz'
```

and update every place that describes the old state, including examples
with checksums. Then run `tools/check_docs.py`: it finds the documents by
itself and checks what can be checked mechanically (example sentences and
checksums, the key lists of every sentence description, logger columns,
paths, menu labels in backticks). It reads tracked files only, so run it
after `git add`. Paths in other repositories are written `owner/repo:path`.
Prose statements (behaviour, figures, reasons) are not covered by it and
need reading.

Status protocol rules: keys are unique across all sentences, the text of
a TXT sentence is at most 61 characters (tests check the worst case), and
`PROTO` changes when an existing key changes meaning after a release.

## Before a release

Read all prose documentation against the code once, in particular
statements about behaviour, defaults, limits and measured or simulated
figures, which `tools/check_docs.py` cannot verify.
