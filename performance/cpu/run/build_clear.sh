set -euo pipefail
mkdir -p bin
python3 -B gen_clear.py
c++ -std=c++17 -O3 -march=native -DNDEBUG -pthread -Wall -Wextra bin/clear_timed.cpp -o bin/clear_timed
