# Chromium-NX prior art

Chromium-NX is reference-only. KaiBench does not vendor, compile, or link it, and it does not store that application's heap targets, stack reservations, image-pool sizes, or alias thresholds as Switch hardware limits or as compatibility rules.

Pinned source, not distributed with KaiBench:

- Repository: `https://github.com/shodowlo/chromium-nx`
- Commit: `b76cc0ac638311e4b73c84c3e06bef0f3fac0eed`
- File: `gx/host_nx.c`
- License: GPL-2.0-only

The notes below describe what that file does. They are not KaiBench measurements.

## What the pinned host layer separates

`largest_free()` walks `svcQueryMemory()` inside one region. It clips each unmapped span to that region's bounds, then aligns both ends. A large unmapped span somewhere else in the process does not count.

`images_reserve()` asks for the stack region and looks for one contiguous unmapped run there, before libnx creates more threads. Thread stacks land in that same region and can split it.

`host_reserve()` asks for the alias region and looks for a contiguous unmapped run there. On the Switch 2 path in this file, guest anonymous data is mapped with `svcMapPhysicalMemory` from memory the process has not already claimed. That is a different resource from the process memory budget and from the host allocator heap.

`__libnx_initheap()` sizes the host heap override and, on the Switch 2 path, returns the rest of the override so the guest can claim it. The host heap, the image pool taken from that heap, and guest physical mappings are separate.

The same file also shows that mapping permission, code memory, and GPU allocations are not implied by a successful `aligned_alloc()` or by a large virtual span. Writable executable mappings and JIT are application policy, not a Host Profile result.

## What KaiBench keeps from this

Host Profile measures each region on its own: stack, alias, heap, ASLR, and the whole process address space. Adjacent unmapped spans are merged, both ends are aligned, and a walk that stops early is recorded as incomplete. It records process memory, heap-override size, and allocator capacity as separate fields. It does not copy that file's heap targets, stack reservations, image-pool size, or alias thresholds, and it does not decide whether another homebrew title can launch.
