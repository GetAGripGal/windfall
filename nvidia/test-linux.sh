#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Tries windfall-nvidia on a real card, on the machine's Linux. As root. No macOS.
# Usage: nvidia/test-linux.sh record|start|compute|restore OUTDIR [FWDIR]
#        nvidia/test-linux.sh serve OUTDIR FWDIR COMMAND...
#   record   changes nothing: PCI state, IOMMU, kernel log. Best with nouveau still bound.
#   start    takes the card off its driver, saves its VBIOS, starts the GSP firmware for 5 s and stops it.
#            Needs FWDIR (fetch_firmware.sh) and a compiler. The card has no driver afterwards.
#   compute  the same, and runs a compute shader in between.
#   serve    the same, and in between runs COMMAND, whose programs reach the card through renderer/test/nvidia_kernel.c.
#   restore  resets the card and gives it back to its driver.
# OUTDIR gets the log and the VBIOS, which is the card maker's: keep it out of git.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
command=${1:-} out=${2:-} fw=${3:-}
[[ "$command" =~ ^(record|start|compute|serve|restore)$ && -n "$out" ]] || { sed -n 4,12p "$0" >&2; exit 2; }
[[ ! $command =~ ^(start|compute|serve)$ || -f "$fw/gsp-570.144.bin" ]] || { echo "$command needs FWDIR, from fetch_firmware.sh" >&2; exit 2; }
[[ $EUID = 0 ]] || { echo "run it as root" >&2; exit 1; }
mkdir -p "$out"
exec > >(tee -a "$out/$command.log") 2>&1
say() { echo "== $* ($(date +%T))"; }

cards=()
for d in /sys/bus/pci/devices/*; do
  [[ "$(cat "$d/vendor")" = 0x10de && "$(cat "$d/class")" = 0x03* ]] && cards+=("$(basename "$d")")
done
[[ ${#cards[@]} = 1 ]] || { echo "found ${#cards[@]} Nvidia graphics cards, want 1"; exit 1; }
gpu=${cards[0]}
dev=/sys/bus/pci/devices/$gpu
driver() { basename "$(readlink "$1/driver" 2>/dev/null || echo none)"; }
say "card $gpu, ID $(cat "$dev/device"), driver $(driver "$dev"), Linux $(uname -rm)"
huge=/run/windfall-nvidia
export WINDFALL_PCI=$gpu WINDFALL_HUGE=$huge

reset_card() {
  say "resetting the card ($(cat "$dev/reset_method" 2>/dev/null || echo unknown))"
  setpci -s "$gpu" COMMAND=0000:0004 # no DMA any more
  echo 1 >"$dev/reset"
  sleep 1
  # Files left by a killed run: the card can't write to them now
  if mountpoint -q "$huge"; then rm -f "$huge"/windfall-nvidia.*; fi
}
unbind() {
  local f
  for f in "/sys/bus/pci/devices/${gpu%.*}".*; do
    if [[ -e "$f/driver" ]]; then
      say "unbinding $(basename "$f") from $(driver "$f")"
      basename "$f" >"$f/driver/unbind"
    fi
  done
}

case $command in
  record)
    lspci -Dvvv -s "${gpu%.*}"
    say "BARs"
    head -6 "$dev/resource"
    say "IOMMU: $(cat "$dev/iommu_group/type" 2>/dev/null || echo none), page size $(getconf PAGESIZE)"
    say "reset methods: $(cat "$dev/reset_method" 2>/dev/null || echo none)"
    say "kernel log"
    dmesg | grep -iE "nouveau|nvidia|${gpu%.*}" || true
    ;;
  start|compute|serve)
    [[ $command = serve ]] && more=56 || more=0 # huge pages, for the memory that the programs share with the card
    CXX=${CXX:-$(command -v clang++ || command -v g++)} "$here/build.sh" "$out/windfall-nvidia"
    tool=$out/windfall-nvidia
    unbind
    # Everything changed here goes back at the end.
    undo=()
    # shellcheck disable=SC2317,SC2329  # called by the trap
    cleanup() {
      local i
      for ((i = ${#undo[@]} - 1; i >= 0; i--)); do eval "${undo[i]}" || true; done
    }
    trap cleanup EXIT
    change() { # FILE VALUE
      local old
      old=$(cat "$1")
      [[ "$old" = "$2" ]] && return
      echo "$2" >"$1"
      undo+=("echo '$old' >'$1'")
    }
    # Without a driver Linux may put the card and the bridge above it to sleep.
    change "$(dirname "$(readlink -f "$dev")")/power/control" on
    change "$dev/power/control" on
    if [[ -e "$dev/iommu_group/type" ]]; then change "$dev/iommu_group/type" identity; fi
    pages=/sys/kernel/mm/hugepages/hugepages-2048kB
    change $pages/nr_hugepages $(($(cat $pages/nr_hugepages) + 56 + more))
    [[ $(cat $pages/free_hugepages) -ge $((48 + more)) ]] || { echo "Linux has only $(cat $pages/free_hugepages) free pages of 2 MiB"; exit 1; }
    mkdir -p "$huge"
    mountpoint -q "$huge" || mount -t hugetlbfs -o pagesize=2M,mode=0700 none "$huge"
    echo 1 >"$dev/enable"
    undo+=("echo 0 >'$dev/enable'")
    say "identify"
    "$tool" identify | tee "$out/identify.txt"
    if grep -q "^GSP firmware is loaded" "$out/identify.txt" || compgen -G "$huge/windfall-nvidia.*" >/dev/null; then
      reset_card
      for ((i = 0; i < 60; i++)); do # an RTX PRO 6000 had not finished after 1 s
        if "$tool" identify >"$out/identify.txt"; then break; fi
        sleep 1
      done
      say "after the reset, $i tries"
      cat "$out/identify.txt"
      grep -q "boot firmware has finished" "$out/identify.txt" || exit 1
    fi
    say "VBIOS and firmware files"
    if grep -q "^chip .*(GB2" "$out/identify.txt"; then # Blackwell starts without its VBIOS
      "$tool" check - "$fw"
    else
      "$tool" save-rom "$out/vbios.rom"
      "$tool" check "$out/vbios.rom" "$fw"
    fi
    say "$command"
    mkdir -p "$out/gsp-logs"
    rc=0
    if [[ $command = serve ]]; then
      export WINDFALL_NVIDIA_CARD=$out/card
      rm -f "$WINDFALL_NVIDIA_CARD"*
      "$tool" serve "$fw" --logs "$out/gsp-logs" &
      server=$!
      for ((i = 0; i < 300; i++)); do
        if [[ -e "$WINDFALL_NVIDIA_CARD" ]] || ! kill -0 $server; then break; fi
        sleep 0.1
      done
      if [[ -e "$WINDFALL_NVIDIA_CARD" ]]; then
        timeout --kill-after=10 "${WINDFALL_TIMEOUT:-300}" "${@:4}" || say "the command ended with $?"
        kill -TERM $server 2>/dev/null || true
      fi
      wait $server || rc=$?
    else
      timeout --kill-after=30 120 "$tool" "$command" "$fw" --hold 5 --logs "$out/gsp-logs" || rc=$?
    fi
    say "$command ended with $rc"
    "$tool" identify || true
    dmesg | tail -20
    exit "$rc"
    ;;
  restore)
    unbind
    reset_card
    for f in "/sys/bus/pci/devices/${gpu%.*}".*; do basename "$f" >/sys/bus/pci/drivers_probe; done
    sleep 3
    if mountpoint -q "$huge"; then umount "$huge"; fi
    say "driver now $(driver "$dev")"
    ;;
esac
