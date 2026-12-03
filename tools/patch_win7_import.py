import sys

# Win7 没有 GetSystemTimePreciseAsFileTime（Win8+）。libc++/spdlog 会静态导入它，
# 这里把 PE 导入名表里的字符串改成 Win7 就有的 GetSystemTimeAsFileTime。
# 两个函数签名一致（LPFILETIME），只是精度从 100ns 降到约 15ms。
OLD = b"GetSystemTimePreciseAsFileTime\x00"
NEW = b"GetSystemTimeAsFileTime\x00"

path = sys.argv[1]
data = bytearray(open(path, "rb").read())
index = data.find(OLD)
count = 0
while index != -1:
    data[index:index + len(OLD)] = NEW + b"\x00" * (len(OLD) - len(NEW))
    count += 1
    index = data.find(OLD, index + len(OLD))
open(path, "wb").write(data)
print(f"patched {count} import name(s) in {path}")
