# Two Mesa bugs that Windfall fixes itself

Windfall draws and compiles shaders with [Mesa](https://mesa3d.org), and changes it with patches. Most of them exist because macOS or Metal needs something Linux doesn't; [radeonsi/README.md](../radeonsi/README.md#changes-to-mesa-we-carry) lists them all. The two on this page fix faults that Linux has too.

They stay here for now. Mesa asks that whoever sends a change understands it fully and describes it in their own words, without AI, and these patches were written with AI. Anyone who knows this code is welcome to take them further.

## Shaders with a lot of memory for each thread

Patch: [`radeonsi/mesa-scratch.patch`](../radeonsi/mesa-scratch.patch), for the driver radeonsi.

When a shader needs more memory than the card has registers for, each thread gets some of the card's memory, called scratch memory. The driver makes one buffer for every thread that can run at once. An RX 9070 XT runs 2,048 waves of up to 64 threads, so 256 KB for each thread adds up to 32 GB.

| What goes wrong in Mesa | What you would see | What the patch does |
|---|---|---|
| The buffer's size is a 32-bit number, so sizes past 4 GB wrap around. The buffer is far too small, but the card is told to use all of it. | The card can write over other memory, or hang | Past 1 GB, fewer waves run at once, so the buffer stays small. A draw or dispatch that still doesn't fit is left out. |
| The driver notes the new size before it has the memory. If there isn't enough, it asks for the same size again for every later shader. | One large shader, and then other things stop being drawn too | The old size and buffer stay in use, so only the large shader is left out. |
| On older cards (Polaris), the driver keeps a lock after such a failure. | The app can freeze | The lock is released. |

Running fewer waves needs one more rule. A buffer made for many small waves can have exactly the size that a few large ones need, and the driver would then use it again while the card still writes to it in the old layout. Buffers for fewer waves are therefore 256 bytes longer, so that the sizes never match.

metal2vulkan's test `shader-linked-reach` led to this: it uses 256 KB for each thread, and hung an RX 9070 XT.

## Loops that are entered in more than one place

Patch: [`mesa/patches/loop-entries.patch`](../mesa/patches/loop-entries.patch), for the shader compiler. It is the same for all cards.

Graphics cards need loops with one way in. A `switch` that jumps into the middle of a loop, or an optimizer that moves code around, can make a loop with several. Mesa rewrites those in `nir_lower_goto_ifs.c`, and gets three things wrong:

| What goes wrong in Mesa | What the patch does |
|---|---|
| It looks for the parts of the loop only once, in an order that changes from run to run. A part that it passes too early is left out. | It looks again until it finds nothing new. |
| It decides once where the loop goes next, though that can change in each round. | It decides again in each round. |
| If such a loop is inside another loop, code that belongs after it can end up inside it. | It remembers which code belongs outside. |

The shader then loses its end, or never finishes. Because of the changing order, the same shader can work in one run and fail in the next. metal2vulkan's test `fixture-forms-switch-into-a-loop` found the first two, and checking the fix with thousands of random loops found the third.

## When we move to a newer Mesa

- If a patch no longer applies, first check whether Mesa has fixed the bug, and drop that part.
- For scratch memory, look at `si_update_spi_tmpring_size` in `si_state_shaders.cpp` and `si_setup_compute_scratch_buffer` in `si_compute.c`. Newer Mesa already releases the lock for compute shaders, but not for task shaders.
- For loops, look at `handle_irreducible` in `nir_lower_goto_ifs.c`.
