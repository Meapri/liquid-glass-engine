"""Uniform offsets, samplers and SPIR-V validity of the four packs. Usage: abi.py <qsb directory>"""
import json, subprocess, sys

QSB = "/usr/lib/qt6/bin/qsb"
BLOCK = {"qt_Matrix": 0, "qt_Opacity": 64, "radiusPx": 68, "bevelPx": 72, "mergePx": 76, "frame": 80,
         "shape0": 96, "shape1": 112, "shape2": 128, "shape3": 144, "sourceMap": 160, "optical": 176,
         "legibility": 192, "overlay": 208, "matFilm": 224, "matKey": 240, "matBounce": 256, "pointerLight": 272}
# name: (samplers, sample instructions, conditional branches or None)
PACKS = {"lumen_refract": (1, 3, None), "lumen_refract_achromatic": (1, 1, None),
         "lumen_morph": (1, 1, 0), "lumen_overlay": (0, 0, None)}

def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout

for name, (samplers, taps, branches) in PACKS.items():
    pack = f"{sys.argv[1]}/{name}.frag.qsb"
    run(QSB, "-x", "reflect", "-o", pack + ".json", pack)
    run(QSB, "-x", "spirv,100", "-o", pack + ".spv", pack)
    run("spirv-val", "--target-env", "vulkan1.0", pack + ".spv")
    info = json.load(open(pack + ".json"))
    block, = info["uniformBlocks"]
    assert {m["name"]: m["offset"] for m in block["members"]} == BLOCK and block["size"] == 288, name
    assert [s["name"] for s in info.get("combinedImageSamplers", [])] == ["backdrop"] * samplers, name
    code = run("spirv-dis", pack + ".spv")
    jumps, reads = code.count("OpBranchConditional"), code.count("OpImageSample")
    assert reads == taps and (branches is None or jumps == branches) and "OpLoopMerge" not in code, (name, reads, jumps)
    print(f"PASS  {name}: 288-byte block, {reads} taps, {jumps} conditional branches, valid SPIR-V")
