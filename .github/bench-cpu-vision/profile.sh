#!/bin/bash
# usage: profile.sh GROUP -o OUT -p PID
# Samples cycles with DWARF call stacks into OUT and counts the GROUP uprobes into OUT.stat until SIGINT.
set -u
group=$1 out=$3 pid=$5
echo "$pid" > "$out.pid"
perf record -F 499 --call-graph dwarf,16384 -o "$out" -p "$pid" &
rec=$!
sudo perf stat -e "$group:*" -x, -o "$out.stat" -p "$pid" &
stat=$!
trap 'kill -INT "$rec" "$stat"' INT
wait
wait
