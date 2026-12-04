#!/usr/bin/env bash
#
# Acceptance driver for the libewf chunk checksum parallel/deferred work.
#
# Runs ewf_checksum_bench for 64/256/1024 MiB images in sync/parallel/
# deferred modes; every run uses built-in chunk-checksum and byte-for-byte
# verification; the best image per configuration is cross-checked with the
# tree ewfverify and optionally an unmodified baseline ewfverify.
# aggregate_report.py then writes summary.json + acceptance-report.md and
# applies the performance gates.
#
# Knobs: SIZES REPEATS THREADS CHUNK_KIB WORKDIR RESULTS_DIR
#        SCALE_THREADS SKIP_THREAD_SCALE REBUILD CC
#        BASELINE_EWFVERIFY BASELINE_LD_LIBRARY_PATH
set -u

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "${SCRIPT_DIR}/.." && pwd)

SIZES=${SIZES:-"64 256 1024"}
REPEATS=${REPEATS:-3}
THREADS=${THREADS:-8}
CHUNK_KIB=${CHUNK_KIB:-1024}
SCALE_THREADS=${SCALE_THREADS:-"1 2 4 8 16"}
SKIP_THREAD_SCALE=${SKIP_THREAD_SCALE:-0}
WORKDIR=${WORKDIR:-/dev/shm/libewf-checksum-acceptance}
RESULTS_DIR=${RESULTS_DIR:-${ROOT}/acceptance/results}
RUNS_DIR=${RESULTS_DIR}/runs
EXT_DIR=${RESULTS_DIR}/external
BENCH=${RESULTS_DIR}/ewf_checksum_bench
EWFVERIFY=${ROOT}/ewftools/ewfverify

mkdir -p "${RUNS_DIR}" "${EXT_DIR}" "${WORKDIR}"

log() { printf '[accept] %s\n' "$*"; }

ensure_library() {
	if [ ! -f "${ROOT}/libewf/.libs/libewf.so.3" ] || [ "${REBUILD:-0}" = "1" ]; then
		log "building libewf from source"
		if [ ! -d "${ROOT}/libcerror" ]; then
			( cd "${ROOT}" && env -u http_proxy -u https_proxy -u HTTP_PROXY -u HTTPS_PROXY \
				-u all_proxy -u ALL_PROXY ./synclibs.sh )
		fi
		if [ ! -f "${ROOT}/configure" ]; then
			[ -f /usr/share/gettext/config.rpath ] && cp /usr/share/gettext/config.rpath "${ROOT}/config.rpath"
			( cd "${ROOT}" && ./autogen.sh )
		fi
		if [ ! -f "${ROOT}/po/Makefile.in.in" ] && [ -f /usr/share/gettext/po/Makefile.in.in ]; then
			cp /usr/share/gettext/po/Makefile.in.in "${ROOT}/po/Makefile.in.in"
		fi
		if [ ! -f "${ROOT}/Makefile" ]; then
			( cd "${ROOT}" && ./configure --disable-static --enable-shared )
		fi
		( cd "${ROOT}" && make -j"$(nproc)" )
	fi
}

build_bench() {
	log "compiling benchmark tool"
	${CC:-gcc} -O2 -Wall -Wextra -std=c11 -DHAVE_CONFIG_H \
		-I"${ROOT}/include" -I"${ROOT}/common" -I"${ROOT}/libewf" -I"${ROOT}/libcerror" \
		"${SCRIPT_DIR}/ewf_checksum_bench.c" \
		-L"${ROOT}/libewf/.libs" -lewf \
		-Wl,-rpath,"${ROOT}/libewf/.libs" \
		-o "${BENCH}"
}

ensure_library
build_bench

best_run_index() {
	local config_prefix=$1
	python3 - "${RUNS_DIR}" "${config_prefix}" <<'PY'
import glob, json, os, sys
runs_dir, prefix = sys.argv[1], sys.argv[2]
best_idx, best_t = None, None
for path in sorted(glob.glob(os.path.join(runs_dir, prefix + "-r*.json"))):
    try:
        d = json.load(open(path))
    except Exception:
        continue
    if not d.get("ok"):
        continue
    t = float(d.get("total_seconds", 1e18))
    idx = os.path.basename(path)[len(prefix) + 2:-5]
    if best_t is None or t < best_t:
        best_t, best_idx = t, idx
print(best_idx if best_idx is not None else "")
PY
}

external_verify() {
	local label=$1 tool=$2 ldpath=$3 image=$4 sidecar=$5
	local out="${EXT_DIR}/${sidecar}.txt" rc=0 md5 result
	if [ -n "${ldpath}" ]; then
		LD_LIBRARY_PATH="${ldpath}" "${tool}" "${image}" > "${out}" 2>&1 || rc=$?
	else
		"${tool}" "${image}" > "${out}" 2>&1 || rc=$?
	fi
	md5=$(grep -E "MD5 hash calculated over data" "${out}" | sed -E 's/.*:[[:space:]]*([0-9a-fA-F]{32}).*/\1/' | head -1)
	if grep -q "ewfverify: SUCCESS" "${out}"; then result=SUCCESS; else result=FAILED; fi
	python3 - "${EXT_DIR}/${sidecar}.json" "${sidecar}" "${label}" "${rc}" "${result}" "${md5:-}" "${image}" "${out}" <<'PY'
import json, sys
out_json, key, label, rc, result, md5, image, log = sys.argv[1:9]
json.dump({
    "key": key, "tool": label, "rc": int(rc), "result": result,
    "md5": md5 or None, "image": image, "log": log,
}, open(out_json, "w"), indent=2)
PY
	log "  external ${label}: ${result} md5=${md5:-N/A} rc=${rc}"
}

run_main_config() {
	local size=$1 mode=$2 threads=$3
	local config="${size}m-${mode}" i key json log rc
	for i in $(seq 1 "${REPEATS}"); do
		key="${config}-r${i}"
		json="${RUNS_DIR}/${key}.json"
		log="${RUNS_DIR}/${key}.log"
		log "  ${size} MiB ${mode} run ${i}/${REPEATS} (threads=${threads})"
		"${BENCH}" --image "${WORKDIR}/${key}" --size-mib "${size}" \
			--chunk-kib "${CHUNK_KIB}" --mode "${mode}" --threads "${threads}" \
			--verify --json-out "${json}" > "${log}" 2>&1
		rc=$?
		if [ "${rc}" -ne 0 ]; then
			log "    run ${i} exited rc=${rc} (see ${log})"
		fi
	done
	local best_idx best_key image
	best_idx=$(best_run_index "${config}")
	if [ -z "${best_idx}" ]; then
		log "  ${config}: no successful run; skipping external verify"
		return 0
	fi
	best_key="${config}-r${best_idx}"
	image="${WORKDIR}/${best_key}.E01"
	log "  ${config}: best run r${best_idx} -> ${image}"
	external_verify "ewfverify-uid66754" "${EWFVERIFY}" "" "${image}" "${config}.new"
	if [ -n "${BASELINE_EWFVERIFY:-}" ] && [ -x "${BASELINE_EWFVERIFY}" ]; then
		external_verify "baseline-ewfverify-20261110" "${BASELINE_EWFVERIFY}" \
			"${BASELINE_LD_LIBRARY_PATH:-}" "${image}" "${config}.baseline"
	fi
	rm -f "${WORKDIR}/${config}-r"*.E01
}

log "sweep start: sizes=${SIZES} repeats=${REPEATS} threads=${THREADS} chunk=${CHUNK_KIB}KiB work=${WORKDIR}"
for size in ${SIZES}; do
	run_main_config "${size}" sync 0
	run_main_config "${size}" parallel "${THREADS}"
	run_main_config "${size}" deferred "${THREADS}"
done

if [ "${SKIP_THREAD_SCALE}" != "1" ]; then
	log "deferred thread scaling at 256 MiB"
	for t in ${SCALE_THREADS}; do
		key="scale-256-deferred-t${t}"
		json="${RUNS_DIR}/${key}.json"
		logf="${RUNS_DIR}/${key}.log"
		log "  scale threads=${t}"
		"${BENCH}" --image "${WORKDIR}/${key}" --size-mib 256 \
			--chunk-kib "${CHUNK_KIB}" --mode deferred --threads "${t}" \
			--verify --json-out "${json}" > "${logf}" 2>&1 || true
		rm -f "${WORKDIR}/${key}.E01"
	done
fi

log "aggregating report"
python3 "${SCRIPT_DIR}/aggregate_report.py" \
	--results-dir "${RESULTS_DIR}" --repo-root "${ROOT}"

if [ -f "${RESULTS_DIR}/summary.json" ]; then
	python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print("[aggregate] gate=%s correctness=%s performance=%s geomean=%.3f" % (d.get("gate"), d.get("gate_correctness"), d.get("gate_performance"), d.get("geomean_speedup_256_1024",0.0))); print("[aggregate] speedups=%s" % d.get("speedups"))' "${RESULTS_DIR}/summary.json"
fi

mkdir -p "${ROOT}/artifacts/acceptance"
cp -f "${RESULTS_DIR}/acceptance-report.md" "${ROOT}/artifacts/acceptance/candidate-acceptance-report.md" 2>/dev/null || true
cp -f "${RESULTS_DIR}/summary.json" "${ROOT}/artifacts/acceptance/candidate-summary.json" 2>/dev/null || true

log "report: ${RESULTS_DIR}/acceptance-report.md"
log "report copy: ${ROOT}/artifacts/acceptance/candidate-acceptance-report.md"

gate=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("gate","FAIL"))' "${RESULTS_DIR}/summary.json" 2>/dev/null || echo FAIL)
if [ "${gate}" = "PASS" ]; then
	exit 0
fi
exit 1
