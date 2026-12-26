#!/usr/bin/env bash
# One line that changes whenever the shaders in the tree would come out different: the patches and the settings they are compiled with.
cd -- "$(dirname -- "$0")/.." && cat patches/*.patch tools/tune_shaders.py tools/assemble_root.sh | sha256sum | cut -d' ' -f1
