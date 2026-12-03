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
    "$output_dir/lexer" \
    "$output_dir/parser" \
    "$output_dir/tacgen" \
    "$output_dir/optimizer" \
    "$output_dir/jagen" \
    "$logf" \
    "$tokenf" \
    "$astf" \
    "$tacf" \
    "$tacrawf" \
    "$jaf" \
    "$classf"

g++ -std=c++17 "lexer.c++" -o "$output_dir/lexer"
g++ -std=c++17 "RDP.c++" -o "$output_dir/parser"
g++ -std=c++17 "tacgen.c++" -o "$output_dir/tacgen"
g++ -std=c++17 "optimizer.c++" -o "$output_dir/optimizer"
g++ -std=c++17 "JAgen.c++" -o "$output_dir/jagen"

"$output_dir/lexer" "$input" "$logf" "$tokenf"
"$output_dir/parser" "$tokenf" "$logf" "$astf"
"$output_dir/tacgen" "$astf" "$logf" "$tacrawf"
"$output_dir/optimizer" "$tacrawf" "$tacf"
"$output_dir/jagen" "$astf" "$tacf" "$logf" "$jaf"
python3 "krakatau_v1/assemble.py" -q -out "$output_dir" "$jaf"

echo "Generated: $classf"
