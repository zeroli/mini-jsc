// 对象形状（Structure）与内联缓存：同形状对象共享 Structure，属性访问命中 IC
function Point(x, y) { this.x = x; this.y = y; }
Point.prototype.len2 = function () { return this.x * this.x + this.y * this.y; };
var total = 0;
for (var i = 0; i < 20000; i++) total += new Point(i % 10, 1).len2();
print("total =", total);
