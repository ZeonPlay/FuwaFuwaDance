#!/bin/sh
# Links object files into one relocatable object whose only public symbol is
# KEEP; every other symbol it defines gets PREFIX in front of its name.  Used
# for the Bullet 3 physics engine: Bullet 2.75 and 3.x define the same class
# names (btRigidBody, ...), so the 3.x copy and the physics code built on it
# are sealed off this way and both engines live in one executable.
#
#   isolate_object.sh OUT KEEP PREFIX LD NM OBJCOPY READELF OBJECTS...
set -eu
out=$1 keep=$2 prefix=$3 ld=$4 nm=$5 objcopy=$6 readelf=$7
shift 7
tmp=$out.tmp.o
map=$out.syms
# --gc-sections drops what KEEP never reaches (needs -ffunction-sections).
"$ld" -r --gc-sections -u "$keep" -o "$tmp" "$@"
# Rename every global symbol it defines, and every COMDAT group signature:
# a group keeps its name otherwise (some, like a constructor's C5/D5 group,
# are named by a local symbol), and the final link would merge it with
# Bullet 2.75's group of the same name and drop one of the two definitions.
{
    "$nm" --defined-only -g "$tmp" | awk 'NF >= 3 { print $3 }'
    "$readelf" -gW "$tmp" | sed -n 's/^COMDAT group section \[ *[0-9]*\] `[^'"'"']*'"'"' \[\(.*\)\] contains.*/\1/p'
} | sort -u | awk -v keep="$keep" -v prefix="$prefix" '$1 != keep { print $1, prefix $1 }' > "$map"
"$objcopy" --redefine-syms="$map" "$tmp" "$out"
rm -f "$tmp"
