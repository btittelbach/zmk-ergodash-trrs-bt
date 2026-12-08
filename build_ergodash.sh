#!/bin/zsh

export ZEPHYR_SDK_INSTALL_DIR=/home/bernhard/source/zephyr-sdk-0.17.4 
for t in right left; do
  uv run west build -s app -b nice_nano//zmk -d build/ergodash_nice_nano_${t} --pristine -- -DSHIELD=ergodash_${t}
  for e in uf2 hex; do
    cp build/ergodash_nice_nano_${t}/zephyr/zmk.$e ./build/ergodash_nice_nano_${t}.$e
  done
done

