// 递归 + 整数算术：观察 LLInt -> Baseline -> DFG -> FTL 的升级
function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
print("fib(25) =", fib(25));
