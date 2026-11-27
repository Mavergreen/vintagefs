# vintagefs: details

vintagefs is free software under the GNU General Public License, version 2 or (at your option) any later version
(`LICENSE`). It includes libhfs from hfsutils (`THIRD-PARTY-NOTICES.txt`).

## A classic HFS volume's identity

Classic HFS stores no UUID, but DiskArbitration wants one (`/etc/fstab` `UUID=` entries, and the volume's identity
across ejects). `vintagefs_hfs.util -k` derives one from the master directory block:

- the input is the 13 bytes `vintagefs-hfs`, then `drCrDate`'s 4 bytes as stored (big-endian), then `drVN`'s length
  byte and its name bytes (MacRoman, at most 27);
- the hash is 128-bit FNV-1a (offset basis `6c62272e07bb014262b821756295c58d`, prime 2^88 + 0x13b);
- its 16 bytes, most significant first, become a UUID with RFC 9562's version 8 and variant bits set, printed in
  uppercase.

The same volume gives the same UUID on every Mac. Renaming the volume, or reformatting it, gives a new one.
