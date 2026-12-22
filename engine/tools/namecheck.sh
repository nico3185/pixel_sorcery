#!/bin/zsh
# namecheck.sh TITLE: the names in the generated C (readable.py) change nothing the compiler makes.
# Generates the C without names (PS_READABLE=0), builds, then with names, builds, from the same tree (same version
# string), and compares the two executables byte for byte. Leaves the C with names and its build in place.
set -e
cd ${0:A:h}/../..
t=$1; g=games/$t; py=$PWD/engine/.venv/bin/python
rom=${PS_ROMS:-${PWD:h}/roms}/$(python3 -c "import json;print(json.load(open('$g/sidebyside.json'))['rom'])")
exe=$(python3 -c "import json;c=json.load(open('$g/sidebyside.json'));print(c.get('exe') or 'build/$t')")
tmp=$(mktemp -d)
for mode in 0 1; do
  (cd $g && PS_READABLE=$mode $py ../../engine/tools/recompiler/generate.py $rom -o src/recomp -c recomp.json >/dev/null)
  ninja -C $g/build >/dev/null
  cp $g/$exe $tmp/$mode
done
a=$(shasum $tmp/0 | cut -c1-40); b=$(shasum $tmp/1 | cut -c1-40)
n=$(grep -c '^#define' $g/src/recomp/recomp_names.h)
if [[ $a == $b ]]; then echo "$t: executable from the C with names ($n macros) IDENTICAL to the one without (sha1 $a)"
else echo "$t: executables DIFFER: without names $a, with names $b ($(cmp -l $tmp/0 $tmp/1 | wc -l | tr -d ' ') bytes)"; rm -rf $tmp; exit 1; fi
rm -rf $tmp
