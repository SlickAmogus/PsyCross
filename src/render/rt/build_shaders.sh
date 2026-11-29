#!/bin/sh
# Regenerates PsyX_rt_spv.inc from the .comp sources. Run from msys2 after
# editing a shader; the generated file is committed so a normal build needs
# neither glslc nor this script.
set -e
cd "$(dirname "$0")"
out=PsyX_rt_spv.inc
: > "$out"
for name in rt_trace rt_blur rt_temporal rt_giblur; do
	glslc --target-env=vulkan1.2 -O -fshader-stage=compute "$name.comp" -o "$name.spv"
	python - "$name" >> "$out" <<'EOF'
import struct, sys
name = sys.argv[1]
data = open(name + ".spv", "rb").read()
words = struct.unpack("<%dI" % (len(data) // 4), data)
print("static const uint32_t s_spv_%s[] = {" % name)
for i in range(0, len(words), 8):
    print("\t" + ", ".join("0x%08x" % w for w in words[i:i + 8]) + ",")
print("};")
EOF
	rm "$name.spv"
done
echo "wrote $out"
