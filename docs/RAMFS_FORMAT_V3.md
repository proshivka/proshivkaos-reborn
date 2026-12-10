# RamFS limits and persistent format v3

RamFS has been enlarged for user programs and the future musl port. The persistent
format is now v3. This is intentionally a destructive format transition: a valid
v1/v2 RamFS superblock is recognized and reformatted as v3; old files are not
migrated or recovered. A damaged or foreign superblock is still left untouched.
A v3 superblock with a different geometry is refused with `BAD_GEOMETRY` rather
than being reformatted automatically.

## Limits

| Resource | v3 limit |
|---|---:|
| Entries (files + directories) | 512 |
| Full path | 255 bytes plus NUL |
| Path component / displayed name | 255 bytes plus NUL |
| Inline RAM window per file | 16 KiB |
| Persistent cluster size | 1 MiB |
| Clusters per file | 256 |
| Maximum file size | 256 MiB + 16 KiB |
| Persistent cluster pool | up to 2 GiB, bounded by disk size |

The 512-entry table and inline windows consume about 8.5 MiB of static kernel
memory, excluding the cluster-map and metadata arrays. A disk image must contain
the enlarged metadata area before any cluster space becomes available. The
current default 64-MiB disk image still works, but leaves roughly 46 MiB for
clusters after v3 metadata and alignment.

## On-disk layout

The superblock occupies sector 0. It records version, entry count, inline-window
size, path size, cluster size, per-file cluster limit and CRC. Each of 512 slots
contains two alternating copies. Each copy consists of a 3-sector header and a
32-sector inline window. The header stores metadata, the path, a 256-entry
cluster map and the CRCs. The cluster pool starts at the next 1-MiB boundary
after the complete slot table.

The slot CRC covers the used metadata/map prefix plus the inline window. Tail
clusters have a separate CRC. Updates are copy-on-write: allocate new clusters,
write data, flush, commit the inactive slot header, then release the old map.
This preserves the old committed version if data writing fails before commit.
As before, a failed/uncertain header flush may leave newly allocated clusters
reserved until the next mount, where the allocator rebuilds ownership from the
committed slot copies.

## Large random writes and truncation

`ramfs_write_at()` and `ramfs_truncate()` now support large files. They stream
through a 4-KiB staging buffer instead of allocating a buffer the size of the
file. Sparse gaps and newly extended ranges are zero-filled. Because the update
is copy-on-write, rewriting an existing large file needs enough free clusters
for the entire replacement tail while the old version remains committed. If
there is not enough temporary space, the operation fails without changing the
old file.

The x86_64 POS ABI exposes `ftruncate` as syscall 27. This is still a native
proshivkaOS ABI, not Linux syscall ABI or a complete POSIX filesystem. Symlinks,
shared open-file descriptions, permissions/ownership, hard links and a real
VFS layer remain future work.
