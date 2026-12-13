// 热循环：触发 OSR entry，FTL 的 LICM 会把不变量提到循环外
function sum(n, k) {
    var s = 0;
    for (var i = 0; i < n; i++) s = s + i * (k + 1);
    return s;
}
print("sum =", sum(100000, 2));
