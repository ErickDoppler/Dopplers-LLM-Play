#include "tts/onnx.h"
#include "tts/kernels.h"
#include "util/sys.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace nn {

Tensor Tensor::floats(std::vector<int64_t> d) {
    Tensor t; t.type = kFloat; t.dims = std::move(d); t.f = std::make_shared<std::vector<float>>(t.size(), 0.f); return t;
}
Tensor Tensor::ints(std::vector<int64_t> d, int type) {
    Tensor t; t.type = type; t.dims = std::move(d); t.i = std::make_shared<std::vector<int64_t>>(t.size(), 0); return t;
}
Tensor Tensor::row(const std::vector<int64_t>& v) { Tensor t = ints({1, (int64_t)v.size()}); *t.i = v; return t; }
Tensor Tensor::scalar(int64_t v) { Tensor t = ints({}); t.ip()[0] = v; return t; }
Tensor Tensor::one(int64_t v) { Tensor t = ints({1}); t.ip()[0] = v; return t; }
Tensor Tensor::oneFloat(float v) { Tensor t = floats({1}); t.fp()[0] = v; return t; }

namespace {

using Dims = std::vector<int64_t>;

struct Attr {
    int64_t i = 0;
    float f = 0;
    std::string s;
    Tensor t;
    Dims ints;
    std::shared_ptr<Graph> g;
};

struct Node {
    std::string op;
    std::vector<int> in, out;           // value numbers, -1 for one left out
    std::map<std::string, Attr> attr;

    int64_t num(const char* name, int64_t def) const { auto it = attr.find(name); return it == attr.end() ? def : it->second.i; }
    float real(const char* name, float def) const { auto it = attr.find(name); return it == attr.end() ? def : it->second.f; }
    Dims list(const char* name) const { auto it = attr.find(name); return it == attr.end() ? Dims() : it->second.ints; }
    std::string text(const char* name) const { auto it = attr.find(name); return it == attr.end() ? std::string() : it->second.s; }
    const Attr* find(const char* name) const { auto it = attr.find(name); return it == attr.end() ? nullptr : &it->second; }
};

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

// ---------- the file (protocol buffers) ----------
struct Reader {
    const uint8_t* p;
    const uint8_t* e;
    bool done() const { return p >= e; }
    uint64_t varint() {
        uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p >= e) fail("the model file is cut off");
            const uint8_t c = *p++;
            v |= (uint64_t)(c & 127) << shift;
            if (c < 128) return v;
        }
        fail("the model file is damaged");
    }
    Reader bytes(size_t n) {
        if ((size_t)(e - p) < n) fail("the model file is cut off");
        Reader r{p, p + n};
        p += n;
        return r;
    }
    // the next field: its number, and either a value or the stretch that holds it
    bool next(int& field, int& wire, uint64_t& value, Reader& sub) {
        if (done()) return false;
        const uint64_t key = varint();
        field = (int)(key >> 3);
        wire = (int)(key & 7);
        if (wire == 0) value = varint();
        else if (wire == 2) sub = bytes((size_t)varint());
        else if (wire == 5) sub = bytes(4);
        else if (wire == 1) sub = bytes(8);
        else fail("the model file is damaged");
        return true;
    }
    std::string str() const { return std::string((const char*)p, (size_t)(e - p)); }
};

void packedInts(int wire, uint64_t value, Reader sub, Dims& out) {
    if (wire == 0) out.push_back((int64_t)value);
    else while (!sub.done()) out.push_back((int64_t)sub.varint());
}

Tensor readTensor(Reader r, std::string& name) {
    int field, wire, type = 0;
    uint64_t v = 0;
    Reader sub{nullptr, nullptr}, raw{nullptr, nullptr};
    Dims dims, whole;
    std::vector<float> reals;
    while (r.next(field, wire, v, sub)) {
        if (field == 1) packedInts(wire, v, sub, dims);
        else if (field == 2) type = (int)v;
        else if (field == 4) { for (const uint8_t* p = sub.p; p + 4 <= sub.e; p += 4) { float f; memcpy(&f, p, 4); reals.push_back(f); } }
        else if (field == 5 || field == 7) packedInts(wire, v, sub, whole);
        else if (field == 8) name = sub.str();
        else if (field == 9) raw = sub;
    }
    Tensor t;
    const size_t bytes = raw.p ? (size_t)(raw.e - raw.p) : 0;
    if (type == kFloat) {
        t = Tensor::floats(dims);
        if (bytes == t.size() * 4) { if (bytes) memcpy(t.fp(), raw.p, bytes); }
        else if (reals.size() == t.size()) *t.f = reals;
        else fail("a weight of the model has the wrong size");
    } else if (type == kInt || type == 6 || type == kBool) {
        t = Tensor::ints(dims, type == kBool ? kBool : kInt);
        const size_t n = t.size(), width = type == kInt ? 8 : type == 6 ? 4 : 1;
        if (bytes == n * width && n) {
            for (size_t i = 0; i < n; i++) {
                if (type == kInt) { int64_t x; memcpy(&x, raw.p + 8 * i, 8); t.ip()[i] = x; }
                else if (type == 6) { int32_t x; memcpy(&x, raw.p + 4 * i, 4); t.ip()[i] = x; }
                else t.ip()[i] = raw.p[i];
            }
        } else if (whole.size() == n) *t.i = whole;
        else if (n) fail("a number list of the model has the wrong size");
    } else fail("the model holds numbers of a type this app does not read (" + std::to_string(type) + ")");
    return t;
}

}  // namespace

struct Graph {
    std::vector<Node> nodes;
    std::vector<std::pair<std::string, int>> inputs, outputs;
    std::vector<std::vector<int>> dead;         // after each node: the values nothing reads again
};

namespace {

struct Loader {
    std::unordered_map<std::string, int> ids;
    std::vector<std::pair<int, Tensor>> fixed;
    int id(const std::string& name) {
        if (name.empty()) return -1;
        auto it = ids.find(name);
        if (it != ids.end()) return it->second;
        const int n = (int)ids.size();
        ids.emplace(name, n);
        return n;
    }

    Attr attribute(Reader r, std::string& name) {
        Attr a;
        int field, wire;
        uint64_t v = 0;
        Reader sub{nullptr, nullptr};
        while (r.next(field, wire, v, sub)) {
            std::string ignored;
            if (field == 1) name = sub.str();
            else if (field == 2) memcpy(&a.f, sub.p, 4);
            else if (field == 3) a.i = (int64_t)v;
            else if (field == 4) a.s = sub.str();
            else if (field == 5) a.t = readTensor(sub, ignored);
            else if (field == 6) a.g = graph(sub);
            else if (field == 8) packedInts(wire, v, sub, a.ints);
        }
        return a;
    }

    std::shared_ptr<Graph> graph(Reader r) {
        auto g = std::make_shared<Graph>();
        int field, wire;
        uint64_t v;
        Reader sub{nullptr, nullptr};
        while (r.next(field, wire, v, sub)) {
            if (field == 1) {
                Node node;
                Reader n = sub, part{nullptr, nullptr};
                int f2, w2;
                uint64_t v2;
                while (n.next(f2, w2, v2, part)) {
                    if (f2 == 1) node.in.push_back(id(part.str()));
                    else if (f2 == 2) node.out.push_back(id(part.str()));
                    else if (f2 == 4) node.op = part.str();
                    else if (f2 == 5) { std::string name; Attr a = attribute(part, name); node.attr[name] = std::move(a); }
                }
                if (node.op == "Constant" && node.attr.count("value") && node.out.size() == 1) fixed.emplace_back(node.out[0], node.attr["value"].t);
                else g->nodes.push_back(std::move(node));
            } else if (field == 5) {
                std::string name;
                Tensor t = readTensor(sub, name);
                fixed.emplace_back(id(name), std::move(t));
            } else if (field == 11 || field == 12) {
                Reader n = sub, part{nullptr, nullptr};
                int f2, w2;
                uint64_t v2;
                while (n.next(f2, w2, v2, part))
                    if (f2 == 1) { const std::string name = part.str(); (field == 11 ? g->inputs : g->outputs).emplace_back(name, id(name)); }
            }
        }
        return g;
    }
};

// ---------- shapes ----------
size_t count(const Dims& d, size_t from, size_t to) { size_t n = 1; for (size_t k = from; k < to; k++) n *= (size_t)d[k]; return n; }

size_t axisOf(int64_t axis, size_t rank) {
    if (axis < 0) axis += (int64_t)rank;
    if (axis < 0 || axis >= (int64_t)std::max<size_t>(rank, 1)) fail("a model step names an axis that is not there");
    return (size_t)axis;
}

Dims wholeList(const Tensor& t) {
    if (!t.i) fail("a model step needs whole numbers");
    return *t.i;
}

Tensor shaped(Tensor t, Dims dims) { t.dims = std::move(dims); return t; }

Tensor like(int type, const Dims& dims) { return type == kFloat ? Tensor::floats(dims) : Tensor::ints(dims, type); }

// copies n values from a to b, whichever kind they are
void copy(const Tensor& a, size_t from, Tensor& b, size_t to, size_t n) {
    if (!n) return;
    if (a.type == kFloat) memcpy(b.fp() + to, a.fp() + from, n * sizeof(float));
    else memcpy(b.ip() + to, a.ip() + from, n * sizeof(int64_t));
}

Dims broadcastDims(const Dims& a, const Dims& b) {
    const size_t rank = std::max(a.size(), b.size());
    Dims out(rank);
    for (size_t k = 0; k < rank; k++) {
        const int64_t x = k + a.size() >= rank ? a[k + a.size() - rank] : 1;
        const int64_t y = k + b.size() >= rank ? b[k + b.size() - rank] : 1;
        if (x != y && x != 1 && y != 1) fail("two tensors of a model step do not fit each other");
        out[k] = x == 1 ? y : x;
    }
    return out;
}

// how far to step in a tensor of dims d for each step of the wider shape
std::vector<size_t> stridesFor(const Dims& d, const Dims& out) {
    std::vector<size_t> s(out.size(), 0);
    size_t step = 1;
    for (size_t k = 0; k < d.size(); k++) {
        const size_t i = d.size() - 1 - k, o = out.size() - 1 - k;
        s[o] = d[i] == 1 ? 0 : step;
        step *= (size_t)d[i];
    }
    return s;
}

// calls inner(outputAt, aAt, bAt, length, aStep, bStep) along the last axis of the broadcast shape
template <class Inner>
void broadcast(const Dims& a, const Dims& b, const Dims& out, const Inner& inner) {
    const size_t rank = out.size(), total = count(out, 0, rank);
    if (!total) return;
    const size_t len = rank ? (size_t)out[rank - 1] : 1;
    const std::vector<size_t> sa = stridesFor(a, out), sb = stridesFor(b, out);
    const size_t stepA = rank ? sa[rank - 1] : 0, stepB = rank ? sb[rank - 1] : 0;
    parallel(total / len, std::max<size_t>(1, 40000 / len), [&](size_t from, size_t to) {
        for (size_t row = from; row < to; row++) {
            size_t rest = row, atA = 0, atB = 0;
            for (size_t k = rank > 1 ? rank - 1 : 0; k-- > 0;) {
                const size_t at = rest % (size_t)out[k];
                rest /= (size_t)out[k];
                atA += at * sa[k];
                atB += at * sb[k];
            }
            inner(row * len, atA, atB, len, stepA, stepB);
        }
    });
}

template <class R, class A, class Op>
void zip(const Dims& da, const Dims& db, const Dims& out, const A* a, const A* b, R* r, Op op) {
    broadcast(da, db, out, [&](size_t o, size_t x, size_t y, size_t n, size_t sx, size_t sy) {
        R* to = r + o;
        const A* p = a + x;
        const A* q = b + y;
        if (sx == 1 && sy == 1) for (size_t i = 0; i < n; i++) to[i] = op(p[i], q[i]);
        else if (sx == 1 && sy == 0) { const A v = *q; for (size_t i = 0; i < n; i++) to[i] = op(p[i], v); }
        else if (sx == 0 && sy == 1) { const A v = *p; for (size_t i = 0; i < n; i++) to[i] = op(v, q[i]); }
        else for (size_t i = 0; i < n; i++) to[i] = op(p[i * sx], q[i * sy]);
    });
}

Tensor arithmetic(const std::string& op, const Tensor& a, const Tensor& b, bool fmod) {
    const Dims dims = broadcastDims(a.dims, b.dims);
    const bool compare = op == "Equal" || op == "Greater" || op == "Less" || op == "LessOrEqual" || op == "GreaterOrEqual";
    const bool logic = op == "And" || op == "Or";
    if (a.type != b.type) fail("a model step mixes kinds of numbers");
    Tensor r = compare || logic ? Tensor::ints(dims, kBool) : like(a.type, dims);
    if (a.type == kFloat) {
        const float *x = a.fp(), *y = b.fp();
        if (compare) {
            int64_t* out = r.ip();
            if (op == "Equal") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return (int64_t)(p == q); });
            else if (op == "Greater") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return (int64_t)(p > q); });
            else if (op == "Less") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return (int64_t)(p < q); });
            else if (op == "LessOrEqual") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return (int64_t)(p <= q); });
            else zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return (int64_t)(p >= q); });
            return r;
        }
        float* out = r.fp();
        if (op == "Add") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return p + q; });
        else if (op == "Sub") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return p - q; });
        else if (op == "Mul") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return p * q; });
        else if (op == "Div") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return p / q; });
        else if (op == "Pow") zip(a.dims, b.dims, dims, x, y, out, [](float p, float q) { return q == 2.f ? p * p : std::pow(p, q); });
        else if (op == "Mod") zip(a.dims, b.dims, dims, x, y, out, [fmod](float p, float q) {
            float m = std::fmod(p, q);
            if (!fmod && m != 0 && (m < 0) != (q < 0)) m += q;
            return m;
        });
        else fail("unknown step " + op);
        return r;
    }
    const int64_t *x = a.ip(), *y = b.ip();
    int64_t* out = r.ip();
    if (op == "Add") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return p + q; });
    else if (op == "Sub") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return p - q; });
    else if (op == "Mul") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return p * q; });
    else if (op == "Div") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return q ? p / q : 0; });
    else if (op == "Mod") zip(a.dims, b.dims, dims, x, y, out, [fmod](int64_t p, int64_t q) {
        if (!q) return (int64_t)0;
        int64_t m = p % q;
        if (!fmod && m != 0 && (m < 0) != (q < 0)) m += q;
        return m;
    });
    else if (op == "Equal") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p == q); });
    else if (op == "Greater") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p > q); });
    else if (op == "Less") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p < q); });
    else if (op == "LessOrEqual") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p <= q); });
    else if (op == "GreaterOrEqual") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p >= q); });
    else if (op == "And") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p && q); });
    else if (op == "Or") zip(a.dims, b.dims, dims, x, y, out, [](int64_t p, int64_t q) { return (int64_t)(p || q); });
    else fail("unknown step " + op);
    return r;
}

template <class Op>
Tensor each(const Tensor& a, Op op) {
    if (a.type != kFloat) fail("a model step needs real numbers");
    Tensor r = Tensor::floats(a.dims);
    const float* x = a.fp();
    float* y = r.fp();
    parallel(a.size(), 16000, [&](size_t from, size_t to) { for (size_t i = from; i < to; i++) y[i] = op(x[i]); });
    return r;
}

// Abramowitz and Stegun 7.1.28, within 3e-7; no branches, so the compiler can do several at once
inline float erfFast(float x) {
    const float a = std::min(std::fabs(x), 4.f);
    float p = 1.f + a * (0.0705230784f + a * (0.0422820123f + a * (0.0092705272f + a * (0.0001520143f + a * (0.0002765672f + a * 0.0000430638f)))));
    p *= p; p *= p; p *= p; p *= p;
    return std::copysign(1.f - 1.f / p, x);
}

Tensor transpose(const Tensor& a, const Dims& permAttr) {
    const size_t rank = a.dims.size();
    Dims perm = permAttr;
    if (perm.empty()) for (size_t k = 0; k < rank; k++) perm.push_back((int64_t)(rank - 1 - k));
    Dims dims(rank);
    for (size_t k = 0; k < rank; k++) dims[k] = a.dims[(size_t)perm[k]];
    Tensor r = like(a.type, dims);
    const size_t total = a.size();
    if (!total) return r;
    std::vector<size_t> stride(rank);
    {
        std::vector<size_t> in(rank);
        size_t s = 1;
        for (size_t k = rank; k-- > 0;) { in[k] = s; s *= (size_t)a.dims[k]; }
        for (size_t k = 0; k < rank; k++) stride[k] = in[(size_t)perm[k]];
    }
    const size_t len = (size_t)dims[rank - 1], step = stride[rank - 1];
    parallel(total / len, std::max<size_t>(1, 20000 / len), [&](size_t from, size_t to) {
        for (size_t row = from; row < to; row++) {
            size_t rest = row, at = 0;
            for (size_t k = rank - 1; k-- > 0;) { at += (rest % (size_t)dims[k]) * stride[k]; rest /= (size_t)dims[k]; }
            if (a.type == kFloat) for (size_t i = 0; i < len; i++) r.fp()[row * len + i] = a.fp()[at + i * step];
            else for (size_t i = 0; i < len; i++) r.ip()[row * len + i] = a.ip()[at + i * step];
        }
    });
    return r;
}

Tensor matmul(const Tensor& a, const Tensor& b) {
    if (a.type != kFloat || b.type != kFloat) fail("MatMul needs real numbers");
    Dims da = a.dims, db = b.dims;
    const bool va = da.size() == 1, vb = db.size() == 1;
    if (va) da.insert(da.begin(), 1);
    if (vb) db.push_back(1);
    const size_t m = (size_t)da[da.size() - 2], k = (size_t)da.back(), n = (size_t)db.back();
    if ((size_t)db[db.size() - 2] != k) fail("MatMul: the sizes do not fit");
    const Dims batchA(da.begin(), da.end() - 2), batchB(db.begin(), db.end() - 2);
    const Dims batch = broadcastDims(batchA, batchB);
    Dims dims = batch;
    if (!va) dims.push_back((int64_t)m);
    if (!vb) dims.push_back((int64_t)n);
    Tensor r = Tensor::floats(dims);
    if (batchB.empty()) {                               // one matrix on the right: the left side's rows are just many rows
        gemm(count(batchA, 0, batchA.size()) * m, n, k, a.fp(), k, b.fp(), n, r.fp(), n);
        return r;
    }
    const std::vector<size_t> sa = stridesFor(batchA, batch), sb = stridesFor(batchB, batch);
    const size_t blocks = count(batch, 0, batch.size());
    for (size_t block = 0; block < blocks; block++) {
        size_t rest = block, atA = 0, atB = 0;
        for (size_t x = batch.size(); x-- > 0;) {
            const size_t at = rest % (size_t)batch[x];
            rest /= (size_t)batch[x];
            atA += at * sa[x];
            atB += at * sb[x];
        }
        gemm(m, n, k, a.fp() + atA * m * k, k, b.fp() + atB * k * n, n, r.fp() + block * m * n, n);
    }
    return r;
}

Tensor gemmStep(const Node& node, const Tensor& a, const Tensor& b, const Tensor* c) {
    const Tensor x = node.num("transA", 0) ? transpose(a, {1, 0}) : a;
    const Tensor y = node.num("transB", 0) ? transpose(b, {1, 0}) : b;
    Tensor r = matmul(x, y);
    const float alpha = node.real("alpha", 1.f), beta = node.real("beta", 1.f);
    if (alpha != 1.f) for (float& v : *r.f) v *= alpha;
    if (c) {
        Tensor add = beta == 1.f ? *c : each(*c, [beta](float v) { return v * beta; });
        r = arithmetic("Add", r, add, false);
    }
    return r;
}

// one-dimensional convolution over {batch, channels, length}
Tensor conv(const Node& node, const Tensor& x, const Tensor& w, const Tensor* bias) {
    if (x.dims.size() != 3 || w.dims.size() != 3) fail("only one-dimensional convolutions are run here");
    const Dims pads = node.list("pads"), strides = node.list("strides"), dil = node.list("dilations");
    const int64_t pl = pads.empty() ? 0 : pads[0], pr = pads.size() > 1 ? pads[1] : 0, stride = strides.empty() ? 1 : strides[0];
    const int64_t d = dil.empty() ? 1 : dil[0], group = node.num("group", 1);
    const size_t batch = (size_t)x.dims[0], C = (size_t)x.dims[1], L = (size_t)x.dims[2];
    const size_t M = (size_t)w.dims[0], inPer = (size_t)w.dims[1], K = (size_t)w.dims[2];
    const int64_t T = ((int64_t)L + pl + pr - (d * ((int64_t)K - 1) + 1)) / stride + 1;
    if (T < 0 || inPer * (size_t)group != C) fail("convolution: the sizes do not fit");
    Tensor r = Tensor::floats({(int64_t)batch, (int64_t)M, T});
    for (size_t n = 0; n < batch; n++) {
        const float* in = x.fp() + n * C * L;
        float* out = r.fp() + n * M * (size_t)T;
        if (stride == 1) {
            for (size_t k = 0; k < K; k++) {
                const int64_t shift = (int64_t)(k * d) - pl;             // out[t] reads in[t + shift]
                const int64_t from = std::max<int64_t>(0, -shift), to = std::min<int64_t>(T, (int64_t)L - shift);
                if (to <= from) continue;
                const size_t len = (size_t)(to - from);
                if (group == 1) {                                    // this tap of every filter as one matrix
                    std::vector<float> tap(M * C);
                    for (size_t i = 0; i < M * C; i++) tap[i] = w.fp()[i * K + k];
                    gemm(M, len, C, tap.data(), C, in + from + shift, L, out + from, (size_t)T);
                } else
                    parallel(M, std::max<size_t>(1, 30000 / (len * inPer + 1)), [&](size_t a, size_t b) {
                        for (size_t m = a; m < b; m++) {
                            const size_t g = m / (M / (size_t)group);
                            for (size_t c = 0; c < inPer; c++)
                                axpy(len, w.fp()[(m * inPer + c) * K + k], in + (g * inPer + c) * L + from + shift, out + m * (size_t)T + from);
                        }
                    });
            }
        } else {
            parallel(M, 1, [&](size_t a, size_t b) {
                for (size_t m = a; m < b; m++) {
                    const size_t g = m / (M / (size_t)group);
                    for (int64_t t = 0; t < T; t++) {
                        float sum = 0;
                        for (size_t c = 0; c < inPer; c++)
                            for (size_t k = 0; k < K; k++) {
                                const int64_t at = t * stride - pl + (int64_t)k * d;
                                if (at >= 0 && at < (int64_t)L) sum += w.fp()[(m * inPer + c) * K + k] * in[(g * inPer + c) * L + (size_t)at];
                            }
                        out[m * (size_t)T + (size_t)t] = sum;
                    }
                }
            });
        }
        if (bias)
            for (size_t m = 0; m < M; m++) { const float v = bias->fp()[m]; float* row = out + m * (size_t)T; for (int64_t t = 0; t < T; t++) row[t] += v; }
    }
    return r;
}

// the last layer of the vocoder: each frame's values are spread over a window of samples and added up
Tensor convTranspose(const Node& node, const Tensor& x, const Tensor& w, const Tensor* bias) {
    if (x.dims.size() != 3 || w.dims.size() != 3 || node.num("group", 1) != 1) fail("this transposed convolution is not run here");
    const Dims pads = node.list("pads"), strides = node.list("strides");
    const int64_t pl = pads.empty() ? 0 : pads[0], pr = pads.size() > 1 ? pads[1] : 0, stride = strides.empty() ? 1 : strides[0];
    const size_t batch = (size_t)x.dims[0], C = (size_t)x.dims[1], L = (size_t)x.dims[2], M = (size_t)w.dims[1], K = (size_t)w.dims[2];
    if (C != (size_t)w.dims[0]) fail("transposed convolution: the sizes do not fit");
    const int64_t T = L ? (int64_t)(L - 1) * stride - pl - pr + (int64_t)K + node.num("output_padding", 0) : 0;
    Tensor r = Tensor::floats({(int64_t)batch, (int64_t)M, T});
    std::vector<float> turned(L * C), frames(L * M * K);
    for (size_t n = 0; n < batch; n++) {
        const float* in = x.fp() + n * C * L;
        for (size_t c = 0; c < C; c++) for (size_t t = 0; t < L; t++) turned[t * C + c] = in[c * L + t];
        std::fill(frames.begin(), frames.end(), 0.f);
        gemm(L, M * K, C, turned.data(), C, w.fp(), M * K, frames.data(), M * K);
        for (size_t m = 0; m < M; m++) {
            float* out = r.fp() + (n * M + m) * (size_t)T;
            for (size_t t = 0; t < L; t++) {
                const int64_t at = (int64_t)t * stride - pl;
                const int64_t from = std::max<int64_t>(0, -at), to = std::min<int64_t>((int64_t)K, T - at);
                if (to > from) axpy((size_t)(to - from), 1.f, frames.data() + (t * M + m) * K + from, out + at + from);
            }
            if (bias) for (int64_t t = 0; t < T; t++) out[t] += bias->fp()[m];
        }
    }
    return r;
}

Tensor layerNorm(const Node& node, const Tensor& x, const Tensor& scale, const Tensor* bias) {
    const size_t axis = axisOf(node.num("axis", -1), x.dims.size());
    const size_t len = count(x.dims, axis, x.dims.size()), rows = count(x.dims, 0, axis);
    if (scale.size() != len) fail("layer normalisation: the sizes do not fit");
    const float eps = node.real("epsilon", 1e-5f);
    Tensor r = Tensor::floats(x.dims);
    parallel(rows, std::max<size_t>(1, 16000 / (len + 1)), [&](size_t from, size_t to) {
        for (size_t row = from; row < to; row++) {
            const float* in = x.fp() + row * len;
            float* out = r.fp() + row * len;
            double sum = 0;
            for (size_t i = 0; i < len; i++) sum += in[i];
            const float mean = (float)(sum / (double)len);
            float square = 0;
            for (size_t i = 0; i < len; i++) { const float d = in[i] - mean; square += d * d; }
            const float inv = 1.f / std::sqrt(square / (float)len + eps);
            for (size_t i = 0; i < len; i++) out[i] = (in[i] - mean) * inv * scale.fp()[i] + (bias ? bias->fp()[i] : 0.f);
        }
    });
    return r;
}

Tensor softmax(const Node& node, const Tensor& x) {
    const size_t axis = axisOf(node.num("axis", -1), x.dims.size());
    if (axis + 1 != x.dims.size()) fail("softmax is run along the last axis only");
    const size_t len = (size_t)x.dims.back(), rows = x.size() / (len ? len : 1);
    Tensor r = Tensor::floats(x.dims);
    parallel(rows, std::max<size_t>(1, 8000 / (len + 1)), [&](size_t from, size_t to) {
        for (size_t row = from; row < to; row++) {
            const float* in = x.fp() + row * len;
            float* out = r.fp() + row * len;
            float top = -INFINITY;
            for (size_t i = 0; i < len; i++) top = std::max(top, in[i]);
            float sum = 0;
            for (size_t i = 0; i < len; i++) { out[i] = std::exp(in[i] - top); sum += out[i]; }
            for (size_t i = 0; i < len; i++) out[i] /= sum;
        }
    });
    return r;
}

Tensor slice(const Tensor& a, const Dims& starts, const Dims& ends, const Dims* axes, const Dims* steps) {
    const size_t rank = a.dims.size();
    Dims from(rank, 0), step(rank, 1), dims = a.dims;
    for (size_t n = 0; n < starts.size(); n++) {
        const size_t k = axisOf(axes ? (*axes)[n] : (int64_t)n, rank);
        const int64_t size = a.dims[k], s = steps ? (*steps)[n] : 1;
        int64_t begin = starts[n], end = ends[n];
        if (begin < 0) begin += size;
        if (end < 0) end += size;
        if (s > 0) {
            begin = std::min(std::max<int64_t>(begin, 0), size);
            end = std::min(std::max<int64_t>(end, 0), size);
            dims[k] = end > begin ? (end - begin + s - 1) / s : 0;
        } else {
            begin = std::min(std::max<int64_t>(begin, 0), size - 1);
            end = std::min(std::max<int64_t>(end, -1), size - 1);
            dims[k] = begin > end ? (begin - end - s - 1) / -s : 0;
        }
        from[k] = begin;
        step[k] = s;
    }
    Tensor r = like(a.type, dims);
    const size_t total = r.size();
    if (!total) return r;
    if (!rank) { copy(a, 0, r, 0, 1); return r; }
    std::vector<size_t> stride(rank);
    size_t s = 1;
    for (size_t k = rank; k-- > 0;) { stride[k] = s; s *= (size_t)a.dims[k]; }
    const size_t len = (size_t)dims[rank - 1];
    for (size_t row = 0; row < total / len; row++) {
        size_t rest = row;
        int64_t at = from[rank - 1];
        for (size_t k = rank - 1; k-- > 0;) {
            at += (from[k] + (int64_t)(rest % (size_t)dims[k]) * step[k]) * (int64_t)stride[k];
            rest /= (size_t)dims[k];
        }
        if (step[rank - 1] == 1) copy(a, (size_t)at, r, row * len, len);
        else for (size_t i = 0; i < len; i++) copy(a, (size_t)(at + (int64_t)i * step[rank - 1]), r, row * len + i, 1);
    }
    return r;
}

Tensor concat(const std::vector<Tensor>& parts, int64_t axisAttr) {
    const size_t rank = parts[0].dims.size(), axis = axisOf(axisAttr, rank);
    Dims dims = parts[0].dims;
    dims[axis] = 0;
    for (auto& p : parts) {
        if (p.dims.size() != rank || p.type != parts[0].type) fail("Concat: the parts do not fit");
        dims[axis] += p.dims[axis];
    }
    Tensor r = like(parts[0].type, dims);
    const size_t outer = count(dims, 0, axis);
    size_t at = 0;
    for (size_t o = 0; o < outer; o++)
        for (auto& p : parts) {
            const size_t n = count(p.dims, axis, rank);
            copy(p, o * n, r, at, n);
            at += n;
        }
    return r;
}

Tensor gather(const Tensor& a, const Tensor& indices, int64_t axisAttr) {
    const size_t axis = axisOf(axisAttr, a.dims.size());
    const size_t outer = count(a.dims, 0, axis), inner = count(a.dims, axis + 1, a.dims.size());
    const int64_t size = a.dims[axis];
    Dims dims(a.dims.begin(), a.dims.begin() + axis);
    dims.insert(dims.end(), indices.dims.begin(), indices.dims.end());
    dims.insert(dims.end(), a.dims.begin() + axis + 1, a.dims.end());
    Tensor r = like(a.type, dims);
    const size_t n = indices.size();
    for (size_t o = 0; o < outer; o++)
        for (size_t i = 0; i < n; i++) {
            int64_t x = indices.ip()[i];
            if (x < 0) x += size;
            if (x < 0 || x >= size) fail("Gather: there is no such row (a voice or sound the model lacks)");
            copy(a, (o * (size_t)size + (size_t)x) * inner, r, (o * n + i) * inner, inner);
        }
    return r;
}

Tensor gatherElements(const Tensor& a, const Tensor& indices, int64_t axisAttr) {
    const size_t rank = a.dims.size(), axis = axisOf(axisAttr, rank);
    Tensor r = like(a.type, indices.dims);
    std::vector<size_t> stride(rank);
    size_t s = 1;
    for (size_t k = rank; k-- > 0;) { stride[k] = s; s *= (size_t)a.dims[k]; }
    const size_t total = r.size();
    for (size_t o = 0; o < total; o++) {
        size_t rest = o, at = 0;
        for (size_t k = rank; k-- > 0;) {
            size_t x = rest % (size_t)indices.dims[k];
            rest /= (size_t)indices.dims[k];
            if (k == axis) {
                int64_t v = indices.ip()[o];
                if (v < 0) v += a.dims[k];
                if (v < 0 || v >= a.dims[k]) fail("GatherElements: out of range");
                x = (size_t)v;
            }
            at += x * stride[k];
        }
        copy(a, at, r, o, 1);
    }
    return r;
}

Tensor expand(const Tensor& a, const Dims& want) {
    const Dims dims = broadcastDims(a.dims, want);
    Tensor r = like(a.type, dims);
    broadcast(a.dims, dims, dims, [&](size_t o, size_t x, size_t, size_t n, size_t sx, size_t) {
        if (sx == 1) copy(a, x, r, o, n);
        else for (size_t i = 0; i < n; i++) copy(a, x, r, o + i, 1);
    });
    return r;
}

Tensor pad(const Node& node, const Tensor& a, const Dims& pads, float value) {
    const std::string mode = node.text("mode").empty() ? "constant" : node.text("mode");
    const size_t rank = a.dims.size();
    if (pads.size() != rank * 2) fail("Pad: the sizes do not fit");
    Dims dims(rank);
    for (size_t k = 0; k < rank; k++) dims[k] = a.dims[k] + pads[k] + pads[k + rank];
    Tensor r = like(a.type, dims);
    const size_t total = r.size();
    for (size_t o = 0; o < total; o++) {
        size_t rest = o, at = 0, s = 1;
        bool inside = true;
        for (size_t k = rank; k-- > 0;) {
            int64_t x = (int64_t)(rest % (size_t)dims[k]) - pads[k];
            rest /= (size_t)dims[k];
            const int64_t n = a.dims[k];
            if (x < 0 || x >= n) {
                if (mode == "reflect" && n > 1) {
                    const int64_t period = 2 * (n - 1);
                    x = ((x % period) + period) % period;
                    if (x >= n) x = period - x;
                } else if (mode == "edge") x = x < 0 ? 0 : n - 1;
                else inside = false;
            }
            if (inside) at += (size_t)x * s;
            s *= (size_t)n;
        }
        if (inside) copy(a, at, r, o, 1);
        else if (r.type == kFloat) r.fp()[o] = value;
        else r.ip()[o] = (int64_t)value;
    }
    return r;
}

Tensor reduce(const std::string& op, const Tensor& a, Dims axes, bool keep) {
    const size_t rank = a.dims.size();
    std::vector<bool> gone(rank, axes.empty());
    for (int64_t x : axes) gone[axisOf(x, rank)] = true;
    Dims dims, full(rank);
    for (size_t k = 0; k < rank; k++) {
        full[k] = gone[k] ? 1 : a.dims[k];
        if (!gone[k] || keep) dims.push_back(full[k]);
    }
    Tensor r = like(a.type, dims);
    const size_t n = count(full, 0, rank), total = a.size();
    std::vector<double> acc(n, op == "ReduceMax" ? -INFINITY : op == "ReduceMin" ? INFINITY : 0);
    const std::vector<size_t> to = stridesFor(full, a.dims);
    for (size_t i = 0; i < total; i++) {
        size_t rest = i, at = 0;
        for (size_t k = rank; k-- > 0;) { at += (rest % (size_t)a.dims[k]) * to[k]; rest /= (size_t)a.dims[k]; }
        const double v = a.type == kFloat ? (double)a.fp()[i] : (double)a.ip()[i];
        if (op == "ReduceMax") acc[at] = std::max(acc[at], v);
        else if (op == "ReduceMin") acc[at] = std::min(acc[at], v);
        else acc[at] += v;
    }
    for (size_t i = 0; i < n; i++) {
        const double v = op == "ReduceMean" && total ? acc[i] / (double)(total / n) : acc[i];
        if (r.type == kFloat) r.fp()[i] = (float)v;
        else r.ip()[i] = (int64_t)v;
    }
    return r;
}

Tensor cumsum(const Node& node, const Tensor& a, int64_t axisAttr) {
    const size_t axis = axisOf(axisAttr, a.dims.size());
    const size_t outer = count(a.dims, 0, axis), len = (size_t)a.dims[axis], inner = count(a.dims, axis + 1, a.dims.size());
    const bool exclusive = node.num("exclusive", 0) != 0, reverse = node.num("reverse", 0) != 0;
    Tensor r = like(a.type, a.dims);
    for (size_t o = 0; o < outer; o++)
        for (size_t i = 0; i < inner; i++) {
            double fsum = 0;
            int64_t isum = 0;
            for (size_t s = 0; s < len; s++) {
                const size_t at = (o * len + (reverse ? len - 1 - s : s)) * inner + i;
                if (a.type == kFloat) {
                    if (exclusive) r.fp()[at] = (float)fsum;
                    fsum += a.fp()[at];
                    if (!exclusive) r.fp()[at] = (float)fsum;
                } else {
                    if (exclusive) r.ip()[at] = isum;
                    isum += a.ip()[at];
                    if (!exclusive) r.ip()[at] = isum;
                }
            }
        }
    return r;
}

Tensor cast(const Tensor& a, int64_t to) {
    if (to == kFloat) {
        if (a.type == kFloat) return a;
        Tensor r = Tensor::floats(a.dims);
        for (size_t i = 0; i < a.size(); i++) r.fp()[i] = (float)a.ip()[i];
        return r;
    }
    if (to != kInt && to != 6 && to != kBool) fail("Cast to a type this app does not have");
    Tensor r = Tensor::ints(a.dims, to == kBool ? kBool : kInt);
    for (size_t i = 0; i < a.size(); i++) {
        const int64_t v = a.type == kFloat ? (to == kBool ? (int64_t)(a.fp()[i] != 0) : (int64_t)a.fp()[i]) : a.ip()[i];
        r.ip()[i] = to == kBool ? (int64_t)(v != 0) : v;
    }
    return r;
}

// the long short-term memory of the speech detector: one direction, the default activations
std::vector<Tensor> lstm(const Tensor& x, const Tensor& w, const Tensor& rw, const Tensor* b, const Tensor* h0, const Tensor* c0) {
    if (x.dims.size() != 3 || w.dims.size() != 3 || w.dims[0] != 1) fail("this LSTM is not run here");
    const size_t seq = (size_t)x.dims[0], batch = (size_t)x.dims[1], in = (size_t)x.dims[2], hidden = (size_t)rw.dims[2];
    Tensor y = Tensor::floats({(int64_t)seq, 1, (int64_t)batch, (int64_t)hidden});
    Tensor hh = Tensor::floats({1, (int64_t)batch, (int64_t)hidden}), cc = Tensor::floats({1, (int64_t)batch, (int64_t)hidden});
    if (h0) *hh.f = *h0->f;
    if (c0) *cc.f = *c0->f;
    std::vector<float> g(4 * hidden);
    for (size_t t = 0; t < seq; t++)
        for (size_t n = 0; n < batch; n++) {
            float* h = hh.fp() + n * hidden;
            float* c = cc.fp() + n * hidden;
            const float* row = x.fp() + (t * batch + n) * in;
            for (size_t u = 0; u < 4 * hidden; u++) {              // input, output, forget, cell
                float s = b ? b->fp()[u] + b->fp()[4 * hidden + u] : 0.f;
                for (size_t k = 0; k < in; k++) s += w.fp()[u * in + k] * row[k];
                for (size_t k = 0; k < hidden; k++) s += rw.fp()[u * hidden + k] * h[k];
                g[u] = s;
            }
            auto sigmoid = [](float v) { return 1.f / (1.f + std::exp(-v)); };
            for (size_t u = 0; u < hidden; u++) {
                c[u] = sigmoid(g[2 * hidden + u]) * c[u] + sigmoid(g[u]) * std::tanh(g[3 * hidden + u]);
                h[u] = sigmoid(g[hidden + u]) * std::tanh(c[u]);
                y.fp()[(t * batch + n) * hidden + u] = h[u];
            }
        }
    return {y, hh, cc};
}

void execute(const Graph& g, std::vector<Tensor>& values, bool top);

void step(const Node& node, std::vector<Tensor>& v) {
    const std::string& op = node.op;
    auto there = [&](size_t i) { return i < node.in.size() && node.in[i] >= 0 && v[(size_t)node.in[i]].type; };
    auto in = [&](size_t i) -> const Tensor& {
        if (!there(i)) fail(op + ": an input is missing");
        return v[(size_t)node.in[i]];
    };
    auto opt = [&](size_t i) -> const Tensor* { return there(i) ? &v[(size_t)node.in[i]] : nullptr; };
    auto out = [&](Tensor t, size_t i = 0) { if (i < node.out.size() && node.out[i] >= 0) v[(size_t)node.out[i]] = std::move(t); };

    if (op == "Add" || op == "Mul" || op == "Sub" || op == "Div" || op == "Mod" || op == "Pow" || op == "Equal" || op == "Greater" ||
        op == "Less" || op == "LessOrEqual" || op == "GreaterOrEqual" || op == "And" || op == "Or")
        out(arithmetic(op, in(0), in(1), node.num("fmod", 0) != 0));
    else if (op == "MatMul") out(matmul(in(0), in(1)));
    else if (op == "Gemm") out(gemmStep(node, in(0), in(1), opt(2)));
    else if (op == "Conv") out(conv(node, in(0), in(1), opt(2)));
    else if (op == "ConvTranspose") out(convTranspose(node, in(0), in(1), opt(2)));
    else if (op == "LayerNormalization") out(layerNorm(node, in(0), in(1), opt(2)));
    else if (op == "Softmax") out(softmax(node, in(0)));
    else if (op == "Erf") out(each(in(0), erfFast));
    else if (op == "Sqrt") out(each(in(0), [](float x) { return std::sqrt(x); }));
    else if (op == "Sin") out(each(in(0), [](float x) { return std::sin(x); }));
    else if (op == "Cos") out(each(in(0), [](float x) { return std::cos(x); }));
    else if (op == "Exp") out(each(in(0), [](float x) { return std::exp(x); }));
    else if (op == "Log") out(each(in(0), [](float x) { return std::log(x); }));
    else if (op == "Tanh") out(each(in(0), [](float x) { return std::tanh(x); }));
    else if (op == "Sigmoid") out(each(in(0), [](float x) { return 1.f / (1.f + std::exp(-x)); }));
    else if (op == "Relu") out(each(in(0), [](float x) { return x > 0 ? x : 0.f; }));
    else if (op == "Round") out(each(in(0), [](float x) { return std::nearbyint(x); }));
    else if (op == "Clip") {
        if (in(0).type == kFloat) {
            const float lo = opt(1) ? opt(1)->fp()[0] : -INFINITY, hi = opt(2) ? opt(2)->fp()[0] : INFINITY;
            out(each(in(0), [lo, hi](float x) { return std::min(std::max(x, lo), hi); }));
        } else {
            Tensor r = Tensor::ints(in(0).dims);
            const int64_t a = opt(1) ? opt(1)->ip()[0] : INT64_MIN, b = opt(2) ? opt(2)->ip()[0] : INT64_MAX;
            for (size_t i = 0; i < r.size(); i++) r.ip()[i] = std::min(std::max(in(0).ip()[i], a), b);
            out(r);
        }
    }
    else if (op == "Not") {
        Tensor r = Tensor::ints(in(0).dims, kBool);
        for (size_t i = 0; i < r.size(); i++) r.ip()[i] = !in(0).ip()[i];
        out(r);
    }
    else if (op == "Where") {
        const Tensor &c = in(0), &a = in(1), &b = in(2);
        const Dims dims = broadcastDims(broadcastDims(c.dims, a.dims), b.dims);
        const Tensor cc = expand(c, dims), aa = expand(a, dims), bb = expand(b, dims);
        Tensor r = like(a.type, dims);
        for (size_t i = 0; i < r.size(); i++) copy(cc.ip()[i] ? aa : bb, i, r, i, 1);
        out(r);
    }
    else if (op == "Identity") out(in(0));
    else if (op == "Constant") {
        if (const Attr* a = node.find("value_ints")) { Tensor t = Tensor::ints({(int64_t)a->ints.size()}); *t.i = a->ints; out(t); }
        else if (const Attr* a2 = node.find("value_int")) out(Tensor::scalar(a2->i));
        else fail("Constant of an unknown kind");
    }
    else if (op == "Cast") out(cast(in(0), node.num("to", kFloat)));
    else if (op == "Shape") {
        const Dims& d = in(0).dims;
        const int64_t rank = (int64_t)d.size();
        int64_t from = node.num("start", 0), to = node.num("end", rank);
        if (from < 0) from += rank;
        if (to < 0) to += rank;
        from = std::min(std::max<int64_t>(from, 0), rank);
        to = std::min(std::max<int64_t>(to, from), rank);
        Tensor r = Tensor::ints({to - from});
        for (int64_t k = from; k < to; k++) r.ip()[k - from] = d[(size_t)k];
        out(r);
    }
    else if (op == "Size") out(Tensor::scalar((int64_t)in(0).size()));
    else if (op == "Reshape") {
        const Tensor& a = in(0);
        Dims want = wholeList(in(1));
        int64_t known = 1, open = -1;
        for (size_t k = 0; k < want.size(); k++) {
            if (want[k] == 0 && !node.num("allowzero", 0) && k < a.dims.size()) want[k] = a.dims[k];
            if (want[k] < 0) open = (int64_t)k;
            else known *= want[k];
        }
        if (open >= 0) want[(size_t)open] = known ? (int64_t)a.size() / known : 0;
        const Tensor r = shaped(a, want);
        if (r.size() != a.size()) fail("Reshape: the sizes do not fit");
        out(r);
    }
    else if (op == "Unsqueeze" || op == "Squeeze") {
        const Tensor& a = in(0);
        const Dims axes = opt(1) ? wholeList(*opt(1)) : node.list("axes");
        Dims dims;
        if (op == "Unsqueeze") {
            const size_t rank = a.dims.size() + axes.size();
            std::vector<bool> one(rank, false);
            for (int64_t x : axes) one[axisOf(x, rank)] = true;
            for (size_t k = 0, j = 0; k < rank; k++) dims.push_back(one[k] ? 1 : a.dims[j++]);
        } else {
            std::vector<bool> drop(a.dims.size(), false);
            if (axes.empty()) for (size_t k = 0; k < a.dims.size(); k++) drop[k] = a.dims[k] == 1;
            else for (int64_t x : axes) drop[axisOf(x, a.dims.size())] = true;
            for (size_t k = 0; k < a.dims.size(); k++) if (!drop[k]) dims.push_back(a.dims[k]);
        }
        out(shaped(a, dims));
    }
    else if (op == "Transpose") out(transpose(in(0), node.list("perm")));
    else if (op == "Slice") {
        Dims starts, ends, axes, steps;
        const Dims *ax = nullptr, *st = nullptr;
        starts = wholeList(in(1));
        ends = wholeList(in(2));
        if (opt(3)) { axes = wholeList(*opt(3)); ax = &axes; }
        if (opt(4)) { steps = wholeList(*opt(4)); st = &steps; }
        out(slice(in(0), starts, ends, ax, st));
    }
    else if (op == "Concat") {
        std::vector<Tensor> parts;
        for (size_t i = 0; i < node.in.size(); i++) parts.push_back(in(i));
        out(concat(parts, node.num("axis", 0)));
    }
    else if (op == "Split") {
        const Tensor& a = in(0);
        const size_t axis = axisOf(node.num("axis", 0), a.dims.size());
        Dims sizes = opt(1) ? wholeList(*opt(1)) : node.list("split");
        if (sizes.empty()) {
            const int64_t n = (int64_t)node.out.size(), each_ = (a.dims[axis] + n - 1) / n;
            for (int64_t i = 0; i < n; i++) sizes.push_back(std::max<int64_t>(0, std::min(each_, a.dims[axis] - i * each_)));
        }
        Dims axes{(int64_t)axis};
        int64_t at = 0;
        for (size_t i = 0; i < node.out.size() && i < sizes.size(); i++) {
            out(slice(a, {at}, {at + sizes[i]}, &axes, nullptr), i);
            at += sizes[i];
        }
    }
    else if (op == "Gather") out(gather(in(0), in(1), node.num("axis", 0)));
    else if (op == "GatherElements") out(gatherElements(in(0), in(1), node.num("axis", 0)));
    else if (op == "Expand") out(expand(in(0), wholeList(in(1))));
    else if (op == "ConstantOfShape") {
        const Dims dims = wholeList(in(0));
        const Attr* a = node.find("value");
        const int type = a ? a->t.type : kFloat;
        Tensor r = like(type, dims);
        if (a) {
            if (type == kFloat) std::fill(r.f->begin(), r.f->end(), a->t.fp()[0]);
            else std::fill(r.i->begin(), r.i->end(), a->t.ip()[0]);
        }
        out(r);
    }
    else if (op == "Range") {
        const Tensor &a = in(0), &b = in(1), &d = in(2);
        if (a.type == kFloat) {
            const float from = a.fp()[0], to = b.fp()[0], by = d.fp()[0];
            const int64_t n = std::max<int64_t>(0, (int64_t)std::ceil((to - from) / by));
            Tensor r = Tensor::floats({n});
            for (int64_t i = 0; i < n; i++) r.fp()[i] = from + by * (float)i;
            out(r);
        } else {
            const int64_t from = a.ip()[0], to = b.ip()[0], by = d.ip()[0];
            const int64_t n = by > 0 ? std::max<int64_t>(0, (to - from + by - 1) / by) : by < 0 ? std::max<int64_t>(0, (from - to - by - 1) / -by) : 0;
            Tensor r = Tensor::ints({n});
            for (int64_t i = 0; i < n; i++) r.ip()[i] = from + by * i;
            out(r);
        }
    }
    else if (op == "Pad") {
        const Dims pads = opt(1) ? wholeList(*opt(1)) : node.list("pads");
        const float value = opt(2) ? (opt(2)->type == kFloat ? opt(2)->fp()[0] : (float)opt(2)->ip()[0]) : node.real("value", 0.f);
        Dims full = pads;
        if (opt(3)) {                                      // pads given for named axes only
            const Dims axes = wholeList(*opt(3));
            const size_t rank = in(0).dims.size();
            full.assign(rank * 2, 0);
            for (size_t i = 0; i < axes.size(); i++) { const size_t k = axisOf(axes[i], rank); full[k] = pads[i]; full[k + rank] = pads[i + axes.size()]; }
        }
        out(pad(node, in(0), full, value));
    }
    else if (op == "CumSum") out(cumsum(node, in(0), in(1).type == kFloat ? (int64_t)in(1).fp()[0] : in(1).ip()[0]));
    else if (op == "ReduceSum" || op == "ReduceMean" || op == "ReduceMax" || op == "ReduceMin") {
        const Dims axes = opt(1) ? wholeList(*opt(1)) : node.list("axes");
        if (axes.empty() && node.num("noop_with_empty_axes", 0)) out(in(0));
        else out(reduce(op, in(0), axes, node.num("keepdims", 1) != 0));
    }
    else if (op == "LSTM") {
        auto r = lstm(in(0), in(1), in(2), opt(3), opt(5), opt(6));
        for (size_t i = 0; i < 3; i++) out(r[i], i);
    }
    else if (op == "If") {
        const Attr* branch = node.find(in(0).ip()[0] ? "then_branch" : "else_branch");
        if (!branch || !branch->g) fail("If without a branch");
        execute(*branch->g, v, false);
        for (size_t i = 0; i < node.out.size() && i < branch->g->outputs.size(); i++) out(v[(size_t)branch->g->outputs[i].second], i);
    }
    else fail("the model uses a step this app cannot run: " + op);
}

void execute(const Graph& g, std::vector<Tensor>& values, bool top) {
    for (size_t n = 0; n < g.nodes.size(); n++) {
        step(g.nodes[n], values);
        if (top) for (int id : g.dead[n]) values[(size_t)id] = Tensor();
    }
}

}  // namespace

Model::Model() = default;
Model::~Model() = default;

bool Model::load(const std::string& path, std::string& err) {
    std::string file;
    if (!sys::readFile(path, file)) { err = "cannot read " + path; return false; }
    try {
        Loader loader;
        Reader r{(const uint8_t*)file.data(), (const uint8_t*)file.data() + file.size()}, sub{nullptr, nullptr};
        int field, wire;
        uint64_t v;
        std::shared_ptr<Graph> g;
        while (r.next(field, wire, v, sub))
            if (field == 7) g = loader.graph(sub);
        if (!g || g->nodes.empty()) fail("there is no model in the file");
        // a value is dropped after the last step that reads it; what a branch reads counts for the step that holds it
        const int n = (int)loader.ids.size();
        std::vector<int> last((size_t)n, -1);
        std::function<void(const Node&, int)> mark = [&](const Node& node, int at) {
            for (int id : node.in) if (id >= 0) last[(size_t)id] = at;
            for (auto& a : node.attr)
                if (a.second.g) {
                    for (auto& inner : a.second.g->nodes) mark(inner, at);
                    for (auto& o : a.second.g->outputs) if (o.second >= 0) last[(size_t)o.second] = at;
                }
        };
        for (size_t i = 0; i < g->nodes.size(); i++) mark(g->nodes[i], (int)i);
        for (auto& o : g->outputs) last[(size_t)o.second] = -1;
        for (auto& f : loader.fixed) last[(size_t)f.first] = -1;
        g->dead.assign(g->nodes.size(), {});
        for (int id = 0; id < n; id++) if (last[(size_t)id] >= 0) g->dead[(size_t)last[(size_t)id]].push_back(id);
        graph_ = std::make_unique<Graph>(std::move(*g));
        fixed_ = std::move(loader.fixed);
        values_ = n;
        return true;
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

bool Model::run(const std::map<std::string, Tensor>& inputs, std::map<std::string, Tensor>& outputs, std::string& err) const {
    if (!graph_) { err = "no model is loaded"; return false; }
    try {
        std::vector<Tensor> values((size_t)values_);
        for (auto& f : fixed_) values[(size_t)f.first] = f.second;
        for (auto& in : graph_->inputs) {
            auto it = inputs.find(in.first);
            if (it != inputs.end()) values[(size_t)in.second] = it->second;
        }
        execute(*graph_, values, true);
        outputs.clear();
        for (auto& o : graph_->outputs) outputs[o.first] = values[(size_t)o.second];
        return true;
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

}  // namespace nn
