// 各层 JIT 共用的差分测试语料：同一段程序在“只用 LLInt”和“强制升级到某一层”下结果必须一致。
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "runtime/Operations.h"
#include "runtime/VM.h"

namespace JITCorpus {

// 每个程序最后一个表达式语句的值就是结果
inline const std::vector<std::string>& programs() {
    static const std::vector<std::string> p = {
        // 算术与循环
        "var s = 0; for (var i = 0; i < 300; i++) s += i; s;",
        "function f(n) { var s = 0; for (var i = 0; i < n; i++) s = s + i * 2; return s; } f(100) + f(200);",
        "function g(a, b) { return a * b - a / b; } var t = 0; for (var i = 1; i < 50; i++) t += g(i, 2); t;",
        "function ov(x) { return x + 1; } var r = []; for (var i = 0; i < 30; i++) r.push(ov(i)); r.push(ov(2147483647)); r.join();",
        "function m(a, b) { return a % b; } m(17, 5) + m(-7, 3) + m(5.5, 2);",
        "function bits(x) { return (x << 3) ^ (x >> 1) | (x & 7) ; } var s = 0; for (var i = 0; i < 100; i++) s += bits(i); s;",
        "function mix(a, b) { return a + b; } var out = ''; for (var i = 0; i < 20; i++) out = mix(out, i); out + mix(1.5, 2);",
        "var x = 10; while (x > 0) { x = x - 3; } x;",
        "function neg(x) { return -x; } neg(5) + neg(0) + neg(-2.5);",
        "var c = 0; for (var i = 0; i < 100; i++) { if (i % 3 == 0) continue; if (i > 90) break; c++; } c;",
        // 函数、闭包、递归
        "function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); } fib(20);",
        "function mk() { var c = 0; return function() { c++; return c; }; } var k = mk(); for (var i = 0; i < 50; i++) k(); k();",
        "function outer(a) { function inner(b) { return a + b; } return inner(10); } var s = 0; for (var i = 0; i < 100; i++) s += outer(i); s;",
        "function ar(a, b, c) { return '' + a + b + c; } ar(1) + ar(1, 2) + ar(1, 2, 3, 4);",
        "function fact(n) { if (n <= 1) return 1; return n * fact(n - 1); } fact(15);",
        // 对象、原型、构造
        "function P(x, y) { this.x = x; this.y = y; } P.prototype.len = function() { return this.x * this.x + this.y * this.y; };"
        "var s = 0; for (var i = 0; i < 100; i++) { var p = new P(i, 1); s += p.len(); } s;",
        "var o = {a: 1, b: 2}; var s = 0; for (var i = 0; i < 100; i++) { o.a = o.a + o.b; } o.a;",
        "function getX(o) { return o.x; } var s = 0; for (var i = 0; i < 100; i++) s += getX(i % 2 ? {x: i} : {y: 0, x: 1}); s;",
        "var a = []; for (var i = 0; i < 100; i++) a[i] = i * i; var s = 0; for (var j = 0; j < a.length; j++) s += a[j]; s;",
        "function F() {} F.prototype.v = 7; var f = new F(); var s = 0; for (var i = 0; i < 50; i++) s += f.v; s + (f instanceof F);",
        "var o = {}; for (var i = 0; i < 30; i++) o['k' + i] = i; var s = 0; for (var i = 0; i < 30; i++) s += o['k' + i]; s;",
        // 异常
        "function t(n) { if (n == 77) throw new Error('boom ' + n); return n; } var s = 0;"
        "for (var i = 0; i < 100; i++) { try { s += t(i); } catch (e) { s += 1000; } } s;",
        "function thrower() { throw 'x'; } function mid() { return thrower(); } var c = 0;"
        "for (var i = 0; i < 60; i++) { try { mid(); } catch (e) { c++; } } c;",
        "function loopThrow() { var s = 0; for (var i = 0; i < 200; i++) { s += i; if (i == 150) throw s; } return s; } var r; try { loopThrow(); } catch (e) { r = e; } r;",
        "function tf() { try { return 1; } finally { } } tf();",
        "function u() { return undefinedVariable; } var msg; try { u(); } catch (e) { msg = e.name; } msg;",
        // 内置函数回调（C++ → JS 重入）
        "[1, 2, 3, 4, 5].map(function(x) { return x * x; }).filter(function(x) { return x > 4; }).reduce(function(a, b) { return a + b; }, 0);",
        "var words = 'the quick brown fox'.split(' '); words.map(function(w) { return w.charAt(0).toUpperCase() + w.slice(1); }).join(' ');",
        "function sum() { var s = 0; for (var i = 0; i < 10; i++) s += Math.floor(i / 3); return s; } var t = 0; for (var i = 0; i < 50; i++) t += sum(); t;",
        // 类型变化（推测失败 → OSR exit）
        "function add(a, b) { return a + b; } var r = 0; for (var i = 0; i < 200; i++) r = add(i, 1); r + add('a', 'b') + add(0.5, 0.25);",
        "function pick(o) { return o.v; } var s = 0; for (var i = 0; i < 200; i++) s += pick({v: i}); s + pick({w: 0, v: 'z'});",
        "function arr(a, i) { return a[i]; } var s = 0; var A = [1, 2, 3]; for (var i = 0; i < 200; i++) s += arr(A, i % 3); s + arr('str', 1) + arr({k: 5}, 'k');",
        "function cmp(a, b) { return a < b; } var c = 0; for (var i = 0; i < 200; i++) if (cmp(i, 100)) c++; c + '' + cmp('a', 'b') + cmp(1.5, 1);",
        "function inc(x) { x++; return x; } var r = 0; for (var i = 0; i < 200; i++) r = inc(r); inc(2147483647) + r;",
        "function g2(x) { var t = x * 2; if (t > 100) return t + 0.5; return t; } var s = 0; for (var i = 0; i < 200; i++) s += g2(i); s;",
        "function typ(x) { return typeof x; } var r = ''; for (var i = 0; i < 100; i++) r = typ(i); r + typ('s') + typ(null) + typ(undefined);",
        "function lp(n) { var s = 0; for (var i = 0; i < n; i++) { s = s + i; } return s; } lp(10) + lp(1000) + lp(70000);",
        "function nested(n) { var s = 0; for (var i = 0; i < n; i++) for (var j = 0; j < i; j++) s += j; return s; } nested(60);",
        "function dbl(n) { var s = 0.5; for (var i = 0; i < n; i++) s = s * 1.01; return Math.round(s * 1000); } dbl(300);",
        "var g = 0; function bump() { g = g + 1; } for (var i = 0; i < 300; i++) bump(); g;",
        "function cl(n) { var acc = 0; function add(v) { acc += v; } for (var i = 0; i < n; i++) add(i); return acc; } cl(300);",
        "function eqs(a, b) { return (a == b) + ':' + (a === b) + ':' + (a != b); } var r; for (var i = 0; i < 100; i++) r = eqs(i, i); r + eqs(1, '1') + eqs(null, undefined);",
        "function str(n) { var s = ''; for (var i = 0; i < n; i++) s += String.fromCharCode(97 + i % 26); return s.length + s.slice(0, 5); } str(500);",
        "function obj(n) { var o = {count: 0}; for (var i = 0; i < n; i++) { o.count++; } return o.count; } obj(500);",
        "function del(n) { var o = {a: 1}; var s = 0; for (var i = 0; i < n; i++) { o.b = i; delete o.b; s += ('b' in o) ? 1 : 0; } return s; } del(100);",
    };
    return p;
}

inline std::string runWith(const std::string& src, const std::function<void(JSC::VM&)>& configure) {
    JSC::VM vm;
    configure(vm);
    try {
        return JSC::toString(vm, vm.evaluate(src));
    } catch (const JSC::JSException&) {
        return "throw " + JSC::toString(vm, vm.exception);
    }
}

inline std::string runLLIntOnly(const std::string& src) {
    return runWith(src, [](JSC::VM& vm) { vm.options.useJIT = false; });
}

}  // namespace JITCorpus
