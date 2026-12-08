#!/usr/bin/env bash

cd "$(dirname "$0")"
set -euo pipefail

bin_dir=${BIN_DIR:-bin}
mkdir -p "$bin_dir"

g++ -std=c++17 "src/lexer.c++" -o "$bin_dir/lexer"
g++ -std=c++17 "src/RDP.c++" -o "$bin_dir/parser"
g++ -std=c++17 "src/tacgen.c++" -o "$bin_dir/tacgen"
g++ -std=c++17 "src/optimizer.c++" -o "$bin_dir/optimizer"
g++ -std=c++17 "src/JAgen.c++" -o "$bin_dir/jagen"

