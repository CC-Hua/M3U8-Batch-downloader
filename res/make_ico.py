import struct, os
root = r"E:\CCHua\Downloads\Ai Work\DouBao\M3U8_Rewrite\res"
sizes = [(16, "app16.png"), (24, "app24.png"), (32, "app32.png"), (48, "app48.png"), (64, "app64.png"), (128, "app128.png"), (256, "app256.png")]
images = []
for size, name in sizes:
    p = os.path.join(root, name)
    data = open(p, "rb").read()
    images.append((size, data))
header = struct.pack("<HHH", 0, 1, len(images))
offset = 6 + 16 * len(images)
entries = b""
payload = b""
for size, data in images:
    entries += struct.pack("<BBBBHHII", size if size < 256 else 0, size if size < 256 else 0, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
    payload += data
open(os.path.join(root, "app.ico"), "wb").write(header + entries + payload)
print("ico bytes", 6 + 16*len(images) + len(payload))
