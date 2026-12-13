// 大量短命对象：分代 GC 的 Eden 回收很快就能把它们清理掉
var keep = [];
for (var i = 0; i < 200000; i++) {
    var o = { v: i, next: null };
    if (i % 1000 == 0) keep.push(o);
}
print("kept", keep.length);
