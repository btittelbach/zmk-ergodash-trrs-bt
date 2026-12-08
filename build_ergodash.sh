#!/bin/zsh

export ZEPHYR_SDK_INSTALL_DIR=/home/bernhard/source/zephyr-sdk-0.17.4 
for t in right left; do
  uv run west build -s app -b nice_nano//zmk -d build/ergodash_nice_nano_${t} --pristine -- -DSHIELD=ergodash_${t} || exit 1
  for e in uf2 hex; do
    cp -v build/ergodash_nice_nano_${t}/zephyr/zmk.$e ./build/ergodash_nice_nano_${t}.$e
  done
done

MPATH=/run/media/$USER/NICENANO
for t in left right; do
  echo "please connect ErgoDash-$t"
  until [[ -d $MPATH ]]; do sleep 1; done
  cp -v ./build/ergodash_nice_nano_${t}.uf2 $MPATH/
  sleep 1
done

