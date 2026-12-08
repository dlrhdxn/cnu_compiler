#!/usr/bin/env bash

invocation_dir=$PWD
script_dir=$(cd "$(dirname "$0")" && pwd)
cd "$script_dir"
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <source.mrs> <output-directory>" >&2
    exit 1
fi

input=$1
output_dir=$2
bin_dir=${BIN_DIR:-"$script_dir/bin"}
if [[ "$input" != /* ]]; then
    input="$invocation_dir/$input"
fi
if [[ "$output_dir" != /* ]]; then
    output_dir="$invocation_dir/$output_dir"
fi


if [[ ! -f "$input" ]]; then
    echo "Input file not found: $input" >&2
    exit 1
fi




if ! mkdir -p "$output_dir"; then
    echo "Cannot create output directory: $output_dir" >&2
    exit 1
fi

input_name=${input##*/}
program_name=${input_name%.*}
logf="$output_dir/$program_name.log"
tokenf="$output_dir/token.txt"
astf="$output_dir/ast.json"
tacf="$output_dir/$program_name.tac"
tacrawf="$output_dir/$program_name.raw.tac"
optlogf="$output_dir/$program_name.optimizer.log"
cfgf="$output_dir/$program_name.cfg.dot"
jaf="$output_dir/Main.j"
classf="$output_dir/Main.class"

rm -f -- \
    "$logf" \
    "$tokenf" \
    "$astf" \
    "$tacf" \
    "$tacrawf" \
    "$optlogf" \
    "$cfgf" \
    "$jaf" \
    "$classf"


"$bin_dir/lexer" "$input" "$logf" "$tokenf"
"$bin_dir/parser" "$tokenf" "$logf" "$astf"
"$bin_dir/tacgen" "$astf" "$logf" "$tacrawf"
"$bin_dir/optimizer" "$tacrawf" "$tacf" --log "$optlogf" --cfg "$cfgf"
"$bin_dir/jagen" "$astf" "$tacf" "$logf" "$jaf"
python3 "krakatau_v1/assemble.py" -q -out "$output_dir" "$jaf"

echo "Generated: $classf"
echo "Optimizer report: $optlogf"
echo "Optimized CFG (Graphviz DOT): $cfgf"
