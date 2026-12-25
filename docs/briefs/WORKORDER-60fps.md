# Work order: faster neural rendering, same picture

For Claude Code, 2026-12-23.

## Goal

Get the processing time per frame as low as possible, one pass, while the picture keeps as much of native as possible.

- **Floor: 90 % of native.** Nothing ships below it.
- Faster at the same picture is a win. A better picture at the same time is a win.
- Judge the picture the way we already do: live in Red Dead Redemption, the image comparison, and the user's eye.
- Two and three passes are for older games and experiments. Leave them working; don't tune them.

## Keep

- Every frame is processed. No skipping, no reusing an old answer.
- Shader changes keep the network's output exactly the same.
- No `sudo` from the agent, no NVIDIA files in the repo.
- The new overlay look in `src/layer/menu.cpp` and the README setting names.
- If a change doesn't clearly help, take it back out.

## What to try, in this order

1. **Trim everything around the network.** Preparing the frame, enlarging the answer and the copies all run at full
   screen size. Make them cheaper: fewer samples in the compose pass, no copies that can be avoided.
2. **Spend detail where the eye looks.** Reshape foveation so the middle of the screen gets more detail and the borders
   give more back, at the same total cost. Aim: the picture of the next quality up, at today's time.
3. **Finish network history.** If it shows no visible gain with the picture standing still, stop there.
   Keep `temporal.interval` from skipping frames.
4. **Rework the network's shaders.** Look at where the time really goes on the 8060S first, then cut the wasted work:
   the reshuffling in the full-size layers and the register overflow in the mid-size ones.

Already tried, don't repeat: removing the FP8 rounding (small gain, big picture loss) and settings-only tuning.

## When done

Add a short entry to `docs/GATES.md`: what changed, time before and after, picture before and after against native,
kept or removed.
