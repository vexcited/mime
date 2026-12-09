#!/usr/bin/env python3
import os
import subprocess
import sys


def git_index_entries():
  out = subprocess.check_output(["git", "ls-files", "-s", "-z"])
  entries = []
  for entry in out.split(b"\0"):
    if not entry:
      continue
    meta, path = entry.split(b"\t", 1)
    entries.append((meta, path))
  return entries


def restore(state_file):
  if not os.path.isfile(state_file):
    return

  prev = {}
  with open(state_file, "rb") as f:
    for entry in f.read().split(b"\0"):
      if not entry:
        continue
      parts = entry.split(b"\t", 2)
      if len(parts) == 3:
        prev[parts[2]] = (parts[0], int(parts[1]))

  for meta, path in git_index_entries():
    cached = prev.get(path)
    if cached and cached[0] == meta and os.path.lexists(path):
      t = cached[1]
      os.utime(path, (t, t), follow_symlinks=False)


def save(state_file):
  os.makedirs(os.path.dirname(state_file), exist_ok=True)
  with open(state_file, "wb") as f:
    for meta, path in git_index_entries():
      t = os.lstat(path).st_mtime_ns // 1_000_000_000
      f.write(meta + b"\t" + str(t).encode() + b"\t" + path + b"\0")


def main():
  if len(sys.argv) != 3 or sys.argv[1] not in ("restore", "save"):
    sys.stderr.write("usage: cache-mtimes.py <restore|save> <state-file>\n")
    sys.exit(2)

  if sys.argv[1] == "restore":
    restore(sys.argv[2])
  else:
    save(sys.argv[2])


if __name__ == "__main__":
  main()
