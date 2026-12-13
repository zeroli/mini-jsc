// 投机失败：先只传整数，DFG 推测为 Int32；后来传入字符串，触发 OSR exit
function add(a, b) { return a + b; }
var r = 0;
for (var i = 0; i < 5000; i++) r = add(i, 1);
print(r, add("a", "b"));
