#!/usr/bin/env bash
# Run test shards in a loop. Save thread backtraces of each run that takes longer than LIMIT_S seconds.
set -u
test_bin=${TEST_BIN:-build/tests/cata_test-tiles}
shards=${SHARDS:-^07-cpu$}
limit=${LIMIT_S:-600}
workers=${WORKERS:-4}
deadline=$(( $(date +%s) + ${DURATION_MIN:-45} * 60 ))
read -r -a seeds <<< "${SEEDS:-time}"
log_dir=$(realpath -m "${LOG_DIR:-hang-logs}")
user_root=${RUNNER_TEMP:-/tmp}/hang-user
mkdir -p "$log_dir" "$user_root"
opts=(--min-duration 20 --use-colour no --error-format=github-action --gpu-backend=software)

build-scripts/run-linux-test-shards.ts --mode file-tags --jobs 4 --non-slow-shards 16 \
  --shard-group "${SHARD_GROUP:-1/2}" --dry-run "$test_bin" -- "${opts[@]}" --rng-seed time > "$log_dir/plan.txt"
names=()
filters=()
while IFS= read -r line; do
  name=${line%%: *}
  [[ $name =~ $shards ]] || continue
  names+=("$name")
  filters+=("${line#*: }")
done < "$log_dir/plan.txt"
cat "$log_dir/plan.txt"
if (( ${#names[@]} == 0 )); then
  echo "no shard matches $shards"
  exit 1
fi
echo "running ${names[*]} with seeds ${seeds[*]}, $workers workers, limit ${limit}s"

thread_states() {
  local pid=$1 t
  for t in /proc/"$pid"/task/*; do
    echo "tid=${t##*/} comm=$(cat "$t/comm") wchan=$(cat "$t/wchan") stat=$(cut -d' ' -f3,14,15 "$t/stat")"
  done
}

watchdog() {
  local pid=$1 id=$2 out=$3 waited=0
  while (( waited < limit )); do
    sleep 5
    waited=$(( waited + 5 ))
    [ -d /proc/"$pid" ] || return 0
  done
  touch "$out.stuck"
  {
    echo "=== stuck run $id after ${limit}s"
    echo "--- thread states (state utime stime)"
    thread_states "$pid"
    sleep 10
    echo "--- thread states 10 s later"
    thread_states "$pid"
    echo "--- gdb"
    timeout 900 gdb -p "$pid" -batch -nx -iex 'set debuginfod enabled off' -ex 'set pagination off' -ex 'info threads' \
      -ex 'thread apply all bt'
  } > "$out.gdb" 2>&1
  kill -9 "$pid"
}

run_one() {
  local id=$1 name=$2 filter=$3 seed=$4
  local out="$log_dir/$id.log" user_dir="$user_root/$id" compute=cpu start code
  [ "$name" = 20-visibility ] && compute=gpu_software
  start=$(date +%s)
  CATA_TEST_COMPUTE_ACCELERATION=$compute stdbuf -oL -eL "$test_bin" --filenames-as-tags "${opts[@]}" \
    --rng-seed "$seed" --durations yes --user-dir="$user_dir" "$filter" > "$out" 2>&1 &
  local pid=$!
  watchdog "$pid" "$id" "$out" &
  local dog=$!
  wait "$pid"
  code=$?
  kill "$dog" 2> /dev/null
  wait "$dog"
  local stuck=0 real_seed
  [ -e "$out.stuck" ] && stuck=1
  real_seed=$(awk '/Randomness seeded to: / { print $NF; exit }' "$out")
  printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$id" "$name" "${real_seed:-$seed}" "$code" "$(( $(date +%s) - start ))" \
    "$stuck" >> "$log_dir/results.tsv"
  echo "$id $name seed=${real_seed:-$seed} code=$code time=$(( $(date +%s) - start ))s stuck=$stuck"
  rm -rf "$user_dir"
}

worker() {
  local w=$1 r=0 i
  while (( $(date +%s) < deadline )); do
    i=$(( (w + r) % ${#names[@]} ))
    run_one "j${JOB_INDEX:-0}-w$w-r$r" "${names[$i]}" "${filters[$i]}" "${seeds[$(( (w + r) % ${#seeds[@]} ))]}"
    r=$(( r + 1 ))
  done
}

for (( w = 0; w < workers; w++ )); do
  worker "$w" &
done
wait

touch "$log_dir/results.tsv"
total=$(wc -l < "$log_dir/results.tsv")
stuck=$(awk -F'\t' '$6 == 1' "$log_dir/results.tsv" | wc -l)
failed=$(awk -F'\t' '$6 == 0 && $4 != 0' "$log_dir/results.tsv" | wc -l)
echo "runs=$total stuck=$stuck failed=$failed"
for f in "$log_dir"/*.gdb; do
  [ -e "$f" ] || continue
  echo "::group::$f"
  cat "$f"
  echo "--- last 60 lines of the run output"
  tail -n 60 "${f%.gdb}"
  echo "::endgroup::"
done
awk -F'\t' '$6 == 0 && $4 != 0 { print $1 }' "$log_dir/results.tsv" | while read -r id; do
  echo "::group::failed $id"
  awk '/FAILED|ERROR|failed/' "$log_dir/$id.log" | head -n 40
  echo "::endgroup::"
done
(( stuck == 0 ))
