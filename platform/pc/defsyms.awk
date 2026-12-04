# Turns the fixed-address symbols of linker.ld into linker flags for the PC build:
#   . = 0x00007000; gDecompBg3Map = .;   ->   -Wl,--defsym=gDecompBg3Map=gPcEwram+0x00007000
#   gNumMusicPlayers = 9;                ->   -Wl,--defsym=gNumMusicPlayers=9
# Pass -v prefix=_ for targets whose C symbols get a leading underscore (32-bit Windows).
/ewram 0x2000000/ { base = "gPcEwram" }
/iwram 0x3000000/ { base = "gPcIwram" }
/^SECTIONS/ { inSections = 1 }

# Absolute values declared before SECTIONS
!inSections && /^g[A-Za-z0-9_]+ = [0-9xXa-fA-F]+;/ {
    name = $1
    value = $3
    sub(/;/, "", value)
    printf "-Wl,--defsym=%s%s=%s\n", prefix, name, value
}

# Offsets inside the ewram / iwram sections
base != "" && /\. = 0x[0-9a-fA-F]+; *[A-Za-z0-9_]+ = \.;/ {
    offset = $3
    sub(/;/, "", offset)
    name = $4
    printf "-Wl,--defsym=%s%s=%s%s+%s\n", prefix, name, prefix, base, offset
}

/>iwram/ { base = "" }
/>ewram/ { base = "" }
