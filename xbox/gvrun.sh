#!/bin/bash
# gvrun.sh <label> [seconds=60] [game name]: on the SERIES X, Game Vault starts a 3DS game (autoplay hook), screenshots
# every 20 s, then pulls our Azahar log. Out: azahar-standalone-src/xbox/out/<label>_*
cd /c/Users/GamerDad/XboxEmu; export MSYS_NO_PATHCONV=1 XB_HOST=192.168.1.70
PY=/c/Users/GamerDad/AppData/Local/Programs/Python/Python312/python.exe; X="$PY -I XemuUWP/tools/xb.py"; O=azahar-standalone-src/xbox/out
L=$1; SECS=${2:-60}; AP=${3:-Super Mario 3D Land}
for f in GamerDad.AzaharForGameVault GamerDad.GameVault; do XB_FAMILY=$f $X stop >/dev/null 2>&1; done; sleep 4
XB_FAMILY=GamerDad.GameVault $X launch >/dev/null; sleep 25
printf '%s' "$AP" > $O/autoplay.txt
XB_FAMILY=GamerDad.GameVault XB_DIR=/LocalState $X put "$(cygpath -w $O/autoplay.txt)" >/dev/null
t0=$(date +%s)
for s in $(seq 20 20 $SECS); do
  while [ $(( $(date +%s) - t0 )) -lt $s ]; do sleep 2; done
  $X shot "$(cygpath -w $O/${L}_$s.png)" >/dev/null 2>&1
  echo "$s s: $(XB_FAMILY='*' $X procs | grep -io -E 'azahar[^ ]*\.exe|citra[^ ]*\.exe' | head -1)"
done
XB_FAMILY=GamerDad.AzaharForGameVault XB_DIR=/LocalState/Azahar $X get xbox_start.txt "$(cygpath -w $O/${L}_log.txt)" >/dev/null 2>&1
tail -${TAILN:-25} $O/${L}_log.txt 2>/dev/null | cut -c1-200
