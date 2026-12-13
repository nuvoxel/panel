#!/usr/bin/env python3
"""memtrace — who holds the panel's internal RAM, from a bench build's allocation trace.

  tools/memtrace.py HOST [--elf build.trace/filla_panel.elf] [--all] [--top 40] [--depth 3]

Needs firmware built with sdkconfig.defaults.memtrace (CONFIG_FILLA_PANEL_MEM_TRACE),
whose GET /api/v1/mem/trace lists every live allocation with its callers. Groups the
internal ones (--all: PSRAM too) by the first caller that is not an allocator and
prints the biggest holders. Python standard library + the IDF toolchain's addr2line.
"""
import argparse
import collections
import http.client
import os
import re
import shutil
import subprocess
import sys

# Frames that only pass an allocation through; the holder is the first frame past them.
ALLOCATOR = re.compile(
    r"^(heap_caps_|multi_heap|tlsf_|malloc|calloc|realloc|free|_malloc_r|_calloc_r|_realloc_r|"
    r"esp_heap_|trace_malloc|record_allocation|pvPortMalloc|pvPortCalloc|"
    r"lv_malloc|lv_calloc|lv_realloc|lv_zalloc|lv_mem_|lv_ll_ins|lv_ll_|"
    r"mem_malloc|mem_calloc|memp_malloc|mem_clib_|do_memp_malloc|"
    r"esp_mbedtls_mem_calloc|mbedtls_calloc|cJSON_New|cJSON_malloc|internal_malloc|"
    r"esp_hosted_malloc|g_h\.funcs|hosted_malloc|hosted_calloc|mempool_|"
    r"strdup|_strdup_r|strndup|asprintf|vasprintf|_vasprintf_r|__ssputs_r|_svfprintf_r|_vfprintf_r|"
    r"operator new|_Znwj|_Znaj|nimble_platform_mem_|os_memblock|bt_osi_mem)"
)


def fetch(host):
    h, _, p = host.partition(":")
    c = http.client.HTTPConnection(h, int(p or 80), timeout=60)
    c.request("GET", "/api/v1/mem/trace")
    r = c.getresponse()
    body = r.read().decode()
    if r.status != 200:
        sys.exit(f"{host}: HTTP {r.status}: {body.strip()}")
    return body


def addr2line():
    for name in ("riscv32-esp-elf-addr2line",):
        p = shutil.which(name)
        if p:
            return p
    sys.exit("riscv32-esp-elf-addr2line not on PATH (source the IDF export.sh)")


def symbolize(elf, addrs):
    addrs = sorted(addrs)
    out = {}
    tool = addr2line()
    for i in range(0, len(addrs), 500):
        chunk = addrs[i:i + 500]
        # a return address points after the call: look up addr-2 so it lands in the caller's line
        res = subprocess.run([tool, "-f", "-C", "-e", elf] + [hex(max(a - 2, 0)) for a in chunk],
                             capture_output=True, text=True, check=True).stdout.splitlines()
        for j, a in enumerate(chunk):
            fn, loc = res[2 * j], res[2 * j + 1]
            loc = re.sub(r".*/(components|managed_components|main|esp-idf)/", r"\1/", loc)
            out[a] = (fn, loc)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host")
    ap.add_argument("--elf", default=os.path.join(os.path.dirname(__file__), "..", "build.trace", "filla_panel.elf"))
    ap.add_argument("--all", action="store_true", help="include PSRAM allocations")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--depth", type=int, default=3, help="caller frames to show per group")
    ap.add_argument("--save", help="also write the raw trace here")
    a = ap.parse_args()

    raw = fetch(a.host)
    if a.save:
        open(a.save, "w").write(raw)
    recs = []
    for line in raw.splitlines():
        if line.startswith("#"):
            print(line)
            continue
        f = line.split()
        if len(f) < 3:
            continue
        kind = f[2]
        if kind == "P" and not a.all:
            continue
        recs.append((int(f[1]), kind, [int(x, 16) for x in f[3:]]))
    syms = symbolize(a.elf, {x for _, _, cs in recs for x in cs})

    groups = collections.defaultdict(lambda: [0, 0, None])
    for size, kind, callers in recs:
        frames = [syms[c] for c in callers]
        k = next((i for i, (fn, _) in enumerate(frames) if not ALLOCATOR.match(fn)), len(frames))
        chain = frames[k:k + a.depth] or frames[-1:] or [("?", "?")]
        key = (kind,) + tuple(fn for fn, _ in chain)
        g = groups[key]
        g[0] += size
        g[1] += 1
        g[2] = chain
    total = collections.Counter()
    for (kind, *_), (b, _, _) in groups.items():
        total[kind] += b
    print("live bytes by kind: " + ", ".join(f"{k}={v}" for k, v in sorted(total.items())) +
          "   (D internal DMA-capable, I internal other, P PSRAM)")
    for key, (b, n, chain) in sorted(groups.items(), key=lambda kv: -kv[1][0])[:a.top]:
        print(f"{b:8d} B {n:5d}x {key[0]}  " + "  <-  ".join(f"{fn} ({loc})" for fn, loc in chain))


if __name__ == "__main__":
    main()
