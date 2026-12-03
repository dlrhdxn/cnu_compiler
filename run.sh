#!/usr/bin/env bash

cd "$(dirname "$0")"
set -euo pipefail


input=$1
output_dir=$2

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <source.mrs> <output-directory>" >&2
    exit 1
fi


if [[ ! -f "$input" ]]; then
    echo "Input file not found: $input" >&2
    exit 1
fi




mkdir -p "$output_dir" 2>/dev/null

input_name=${input##*/}
program_name=${input_name%.*}
logf="$output_dir/$program_name.log"
tokenf="$output_dir/token.txt"
astf="$output_dir/ast.json"
tacf="$output_dir/$program_name.tac"
tacrawf="$output_dir/$program_name.raw.tac"
jaf="$output_dir/Main.j"
classf="$output_dir/Main.class"

rm -f -- \
    "$logf" \
    "$tokenf" \
    "$astf" \
    "$tacf" \
    "$tacrawf" \
    "$jaf" \
    "$classf"


"bin/lexer" "$input" "$logf" "$tokenf"
"bin/parser" "$tokenf" "$logf" "$astf"
"bin/tacgen" "$astf" "$logf" "$tacrawf"
"bin/optimizer" "$tacrawf" "$tacf"
"bin/jagen" "$astf" "$tacf" "$logf" "$jaf"
python3 "krakatau_v1/assemble.py" -q -out "$output_dir" "$jaf"

echo "Generated: $classf"
