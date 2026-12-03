#!/usr/bin/env bash

cd "$(dirname "$0")"
set -euo pipefail

g++ -std=c++17 "src/lexer.c++" -o "bin/lexer"
g++ -std=c++17 "src/RDP.c++" -o "bin/parser"
g++ -std=c++17 "src/ast_optimizer.c++" -o "bin/ast_optimizer"
g++ -std=c++17 "src/tacgen.c++" -o "bin/tacgen"
g++ -std=c++17 "src/optimizer.c++" -o "bin/optimizer"
g++ -std=c++17 "src/JAgen.c++" -o "bin/jagen"

