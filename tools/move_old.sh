#!/bin/bash
# The project was called linux-amdnr-rdna3 at first: moves settings, shaders and weights of that time to the new names.
set -euo pipefail
config=${XDG_CONFIG_HOME:-$HOME/.config}; share=$HOME/.local/share
if [[ -d $config/amdnr && ! -e $config/everlit ]]; then mv -- "$config/amdnr" "$config/everlit"; echo "Settings moved to $config/everlit"; fi
if [[ -d $share/amdnr && ! -e $share/everlit ]]; then
  mv -- "$share/amdnr" "$share/everlit"; echo "Shaders and weights moved to $share/everlit"
  for l in "$share"/everlit/root/dlssnr-amd/*.bin; do   # they point at the weights by their full path
    [[ -L $l ]] || continue
    to=$(readlink -- "$l"); [[ $to == "$share/amdnr/"* ]] && ln -sfn -- "$share/everlit/${to#"$share/amdnr/"}" "$l"
  done
fi
exit 0
