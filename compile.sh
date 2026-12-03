#!/usr/bin/env bash

cd "$(dirname "$0")"
set -euo pipefail

g++ -std=c++17 "lexer.c++" -o "bin/lexer"
g++ -std=c++17 "RDP.c++" -o "bin/parser"
g++ -std=c++17 "tacgen.c++" -o "bin/tacgen"
g++ -std=c++17 "optimizer.c++" -o "bin/optimizer"
g++ -std=c++17 "JAgen.c++" -o "bin/jagen"

