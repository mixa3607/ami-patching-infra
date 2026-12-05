#!/usr/bin/env bash
# Repeatable multi-stage benchmark suite for Axiomtek IMB760 (Dual Ice Lake-SP 72C/144T, 256 GiB)
# Usage: /opt/bench/run-suite.sh <stage-name> [mode: full|quick|stress]
#   full   (default): MLC + 7-Zip + Valkey + y-cruncher (1b, 2.5b) + Blender 5.3 + Geekbench 6
#   quick:            MLC + 7-Zip (1T, 144T) + y-cruncher (1b) + Valkey (no Blender/Geekbench)
#   stress:           RAM OC stability validation: MLC 60s read-integrity + 60s 1:1 RW + y-cruncher VT3 60s
set -euo pipefail

STAGE="${1:-unnamed}"
MODE="${2:-full}"
TS="$(date -u +%Y%m%dT%H%M%SZ)"
OUT_DIR="/opt/bench/results/${STAGE}_${TS}"
mkdir -p "$OUT_DIR"

log() {
  echo "[$(date -u +%H:%M:%S)] $*" | tee -a "$OUT_DIR/run.log"
}

snapshot_health() {
  local label="$1"
  local outfile="$2"
  {
    echo "=== HEALTH SNAPSHOT: $label ($(date -u +%Y-%m-%dT%H:%M:%SZ)) ==="
    sudo modprobe msr 2>/dev/null || true
    sudo python3 - <<'PY'
import glob, os, struct

def rtxt(p):
    try:
        return open(p).read().strip()
    except Exception:
        return "N/A"

print(f"governor={rtxt('/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor')} "
      f"epp={rtxt('/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference')} "
      f"cpuidle={rtxt('/sys/devices/system/cpu/cpuidle/current_driver')} "
      f"thp={rtxt('/sys/kernel/mm/transparent_hugepage/enabled')}")

# Representative CPU per socket
sockets = {}
for d in sorted(glob.glob('/sys/devices/system/cpu/cpu[0-9]*'), key=lambda x: int(x.rsplit('cpu', 1)[1])):
    c = int(d.rsplit('cpu', 1)[1])
    pkg = int(open(f'{d}/topology/physical_package_id').read())
    sockets.setdefault(pkg, c)

for s, c in sorted(sockets.items()):
    try:
        fd = os.open(f'/dev/cpu/{c}/msr', os.O_RDONLY)
        r = lambda m: struct.unpack('<Q', os.pread(fd, 8, m))[0]
        v64f = r(0x64f)
        print(f"CPU{s} (cpu{c}): 0x1fc=0x{r(0x1fc):x} 0x620=0x{r(0x620):04x} 0x774=0x{r(0x774):08x} "
              f"| 0x64f=0x{v64f:x} VR_HOT_log={(v64f>>22)&1} VR_TDC_log={(v64f>>23)&1} PROCHOT_log={(v64f>>16)&1}")
        os.close(fd)
    except Exception as e:
        print(f"CPU{s} MSR err: {e}")

# Package temps + nct7802 board temps
for hw in sorted(glob.glob('/sys/class/hwmon/hwmon*')):
    name = rtxt(f'{hw}/name')
    if name in ('coretemp', 'nct7802'):
        items = []
        for t in sorted(glob.glob(f'{hw}/temp*_input')):
            idx = os.path.basename(t).split('_')[0]
            lbl = rtxt(f'{hw}/{idx}_label')
            val = rtxt(t)
            if val.isdigit():
                c_val = int(val) / 1000.0
                if name == 'nct7802' or 'Package' in lbl:
                    items.append(f"{lbl or idx}={c_val:.1f}C")
        if items:
            print(f"hwmon {name} ({os.path.basename(hw)}): " + ", ".join(items))

# EDAC counts
ce, ue = 0, 0
for f in glob.glob('/sys/devices/system/edac/mc/mc*/ce_count'):
    ce += int(rtxt(f) or 0)
for f in glob.glob('/sys/devices/system/edac/mc/mc*/ue_count'):
    ue += int(rtxt(f) or 0)
print(f"EDAC: CE={ce} UE={ue}")
PY
    mce=$(sudo dmesg | grep -ciE "hardware error|mce:|corrected error|uncorrected error" || true)
    echo "DMESG_MCE_LINES=$mce"
  } | tee -a "$outfile"
}

run_mlc_bench() {
  log ">>> [1/6] Intel MLC v3.12 (latency + bandwidth)"
  local orig_thp
  orig_thp=$(sed -n 's/.*\[\([^]]*\)\].*/\1/p' /sys/kernel/mm/transparent_hugepage/enabled)
  echo always | sudo tee /sys/kernel/mm/transparent_hugepage/enabled >/dev/null
  trap 'echo "${orig_thp:-madvise}" | sudo tee /sys/kernel/mm/transparent_hugepage/enabled >/dev/null || true' RETURN

  {
    echo "=== IDLE LATENCY SEQ (-c0 -i0 -b200000 -t3) ==="
    sudo mlc --idle_latency -c0 -i0 -b200000 -t3
    echo "=== IDLE LATENCY RANDOM (-c0 -i0 -b200000 -r -t3) ==="
    sudo mlc --idle_latency -c0 -i0 -b200000 -r -t3
    echo "=== LATENCY MATRIX (-b200000) ==="
    sudo mlc --latency_matrix -b200000
    echo "=== PEAK INJECTION BANDWIDTH (-X) ==="
    sudo mlc --peak_injection_bandwidth -X
    echo "=== MAX BANDWIDTH (-X) ==="
    sudo mlc --max_bandwidth -X
    echo "=== LOADED LATENCY INTEGRITY (-X -d0 -R -I -t5) ==="
    sudo mlc --loaded_latency -X -d0 -R -I -t5
  } 2>&1 | tee "$OUT_DIR/mlc.txt"

  echo "${orig_thp:-madvise}" | sudo tee /sys/kernel/mm/transparent_hugepage/enabled >/dev/null
  trap - RETURN
}

run_7zip() {
  log ">>> [2/6] 7-Zip 23.01 (1T, 36T, 144T)"
  {
    echo "=== 7-ZIP 1T (-mmt=1) ==="
    7z b -mmt=1
    echo "=== 7-ZIP 36T (-mmt=36) ==="
    7z b -mmt=36
    echo "=== 7-ZIP ALL THREADS (144T) ==="
    7z b
  } 2>&1 | tee "$OUT_DIR/7zip.txt"
}

run_valkey() {
  log ">>> [3/6] Valkey 7.2 (single-thread latency/throughput + 8 IO-threads throughput)"
  local vpid=""
  cleanup_valkey() {
    if [ -n "${vpid:-}" ] && kill -0 "$vpid" 2>/dev/null; then
      kill "$vpid" 2>/dev/null || true
      wait "$vpid" 2>/dev/null || true
    fi
    vpid=""
  }
  trap cleanup_valkey RETURN

  {
    echo "=== VALKEY SINGLE-THREAD SERVER (pinned cpu0) ==="
    taskset -c 0 valkey-server --port 16379 --bind 127.0.0.1 --save "" --appendonly no --loglevel warning >/dev/null 2>&1 &
    vpid=$!
    sleep 1
    echo "--- P=1, d=64B, c=50, n=500000 (latency + RPS) ---"
    taskset -c 1-8 valkey-benchmark -h 127.0.0.1 -p 16379 -t set,get -n 500000 -c 50 -P 1 -d 64 -r 100000 --threads 4
    echo "--- P=16, d=256B, c=50, n=2000000 (pipelined throughput) ---"
    taskset -c 1-8 valkey-benchmark -h 127.0.0.1 -p 16379 -t set,get -n 2000000 -c 50 -P 16 -d 256 -r 100000 --threads 4
    cleanup_valkey

    echo "=== VALKEY 8 IO-THREADS SERVER (NUMA node 0) ==="
    numactl --cpunodebind=0 --membind=0 valkey-server --port 16379 --bind 127.0.0.1 --save "" --appendonly no --io-threads 8 --io-threads-do-reads yes --loglevel warning >/dev/null 2>&1 &
    vpid=$!
    sleep 1
    echo "--- IO8 P=16, d=256B, c=100, n=4000000 (scaled throughput) ---"
    numactl --cpunodebind=0 --membind=0 valkey-benchmark -h 127.0.0.1 -p 16379 -t set,get -n 4000000 -c 100 -P 16 -d 256 -r 200000 --threads 8
    cleanup_valkey
  } 2>&1 | tee "$OUT_DIR/valkey.txt"

  trap - RETURN
}

run_ycruncher() {
  log ">>> [4/6] y-cruncher v0.8.7 (Pi 1b & 2.5b)"
  {
    echo "=== Y-CRUNCHER PI 1B ==="
    (cd "$OUT_DIR" && y-cruncher skip-warnings pause:-2 bench 1b -od:0)
    if [ "$MODE" = "full" ]; then
      sleep 5
      echo "=== Y-CRUNCHER PI 2.5B ==="
      (cd "$OUT_DIR" && y-cruncher skip-warnings pause:-2 bench 2.5b -od:0)
    fi
  } 2>&1 | tee "$OUT_DIR/ycruncher.txt"
  snapshot_health "post-ycruncher" "$OUT_DIR/health.log"
  sleep 5
}

run_blender() {
  log ">>> [5/6] Blender Benchmark CLI 3.3.0 (Blender 5.3.0: monster, junkshop, classroom)"
  blender-benchmark benchmark -b 5.3.0 --device-type CPU --json monster junkshop classroom \
    2>"$OUT_DIR/blender.stderr.log" | tee "$OUT_DIR/blender.json"
  snapshot_health "post-blender" "$OUT_DIR/health.log"
  sleep 5
}

run_geekbench() {
  log ">>> [6/6] Geekbench 6.7.1 CPU"
  geekbench6 --cpu 2>&1 | tee "$OUT_DIR/geekbench6.txt"
  local url
  url=$(grep -oE 'https://browser\.geekbench\.com/v6/cpu/[0-9]+' "$OUT_DIR/geekbench6.txt" | head -n 1 || true)
  if [ -n "$url" ]; then
    log "Fetching Geekbench 6 scores from $url"
    curl -fsSL "$url" -o "$OUT_DIR/geekbench6.html" 2>/dev/null || true
    python3 - "$OUT_DIR/geekbench6.html" <<'PY' | tee -a "$OUT_DIR/geekbench6.txt"
import re, sys
try:
    html = open(sys.argv[1]).read()
    scores = re.findall(r"<div class=['\"]score['\"]>\s*([0-9]+)\s*</div>", html)
    if len(scores) >= 2:
        print(f"\nPARSED_GEEKBENCH6_SINGLE={scores[0]}")
        print(f"PARSED_GEEKBENCH6_MULTI={scores[1]}")
except Exception as e:
    print(f"Parse error: {e}")
PY
  fi
}

run_stress() {
  log ">>> [STRESS] RAM OC Stability Validation (MLC 60s -R -I + 60s -W5 + y-cruncher VT3 60s)"
  {
    echo "=== MLC 60s READ INTEGRITY (-X -d0 -R -I -t60) ==="
    sudo mlc --loaded_latency -X -d0 -R -I -t60
    sleep 5
    echo "=== MLC 60s 1:1 READ+WRITE (-X -d0 -W5 -t60) ==="
    sudo mlc --loaded_latency -X -d0 -W5 -t60
    sleep 5
    echo "=== Y-CRUNCHER STRESS VT3 (64G, 60s) ==="
    (cd "$OUT_DIR" && y-cruncher skip-warnings pause:-2 stress -M:64G -D:60 -TL:65 VT3)
  } 2>&1 | tee "$OUT_DIR/stress.txt"
}

# --- Main ---
log "Starting IMB760 benchmark suite: stage=${STAGE} mode=${MODE} out=${OUT_DIR}"

{
  echo "STAGE=$STAGE"
  echo "MODE=$MODE"
  echo "TIMESTAMP=$TS"
  uname -a
  cat /proc/cmdline
  sudo dmesg | grep -iE "Refined TSC|microcode:" | head -n 5
  lscpu | grep -E "Model name|Socket|Core|Thread|NUMA|MHz"
  numactl --hardware
} > "$OUT_DIR/sysinfo.txt" 2>&1

snapshot_health "pre-run" "$OUT_DIR/health.log"

if [ "$MODE" = "stress" ]; then
  run_stress
else
  run_mlc_bench
  run_7zip
  run_valkey
  run_ycruncher
  if [ "$MODE" = "full" ]; then
    run_blender
    run_geekbench
  fi
fi

snapshot_health "post-run" "$OUT_DIR/health.log"
log "Finished suite! Output directory: $OUT_DIR"
