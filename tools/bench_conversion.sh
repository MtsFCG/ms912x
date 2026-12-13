#!/bin/bash
# Compila ms912x_simd.c fuera del kernel y mide/verifica la conversión.
set -e
R="$(cd "$(dirname "$0")/.." && pwd)"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
printf '#include <stdint.h>\ntypedef uint32_t u32; typedef uint8_t u8; typedef uint16_t u16;\n' > "$T/types.h"
sed -e 's|#include <linux/types.h>|#include "types.h"|' -e '/#include <linux\/kernel.h>/d' \
    -e '/#include "ms912x.h"/d' "$R/ms912x_simd.c" > "$T/simd.c"
gcc -O3 -mavx2 -c "$T/simd.c" -o "$T/simd.o"
gcc -O2 -I"$T" "$R/tools/bench_conversion.c" "$T/simd.o" -o "$T/bench"
"$T/bench"
