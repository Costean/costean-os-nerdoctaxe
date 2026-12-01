#!/bin/bash
# Costean OS host unit tests: pool split + failover, scheduler, governor/auto-tune, long history,
# per-chip health, firmware alerts, auto-tune searcher, pool URLs, per-profile tune locks,
# opt-in voltage raise / weak-chip trim while tuning (2.0.1).
# usage: test/costean/run.sh   (from the repository root). Needs g++ with AddressSanitizer.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd); W=${TMPDIR:-/tmp}/costean-unit; mkdir -p $W
F="-std=c++17 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
S=$ROOT/main/costean; T=$ROOT/test/costean; rc=0
g++ $F $T/test_pool_split.cpp $S/pool_split.cpp -o $W/t_split
g++ $F $T/test_scheduler.cpp $S/scheduler.cpp $S/tuning.cpp -o $W/t_sched
g++ $F $T/test_tuning.cpp $S/tuning.cpp $S/rollup.cpp -o $W/t_tune
g++ $F $T/test_chip_health.cpp $S/chip_health.cpp $S/tuning.cpp -o $W/t_chip
g++ $F $T/test_alerts.cpp $S/alert_rules.cpp -o $W/t_alert
g++ $F $T/test_searcher.cpp $S/tuning.cpp -o $W/t_search
g++ $F $T/test_pool_url.cpp -o $W/t_url
g++ $F $T/test_profile_locks.cpp $S/tuning.cpp $S/scheduler.cpp -o $W/t_locks
g++ $F $T/test_volt_raise.cpp $S/tuning.cpp -o $W/t_volt
for t in t_split t_sched t_tune t_chip t_alert t_search t_url t_locks t_volt; do $W/$t || rc=1; done
exit $rc
