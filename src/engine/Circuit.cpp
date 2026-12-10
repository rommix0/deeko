#include "Circuit.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>

namespace deeko {

namespace {
constexpr double kVt = 0.02585;   // thermal voltage at about 27 C
constexpr double kGmin = 1e-12;   // conductance from every node and across every junction (keeps DC solvable)
constexpr int kMaxIter = 60;      // Newton iterations per solve (the snare's noise-switched Q12 needs up to ~40)
constexpr double kTol = 1e-6;     // volts
constexpr int kSubDepth = 4;      // halvings of a failed sample: a regenerative flip lands within h / 16
constexpr int kJumpSteps = 400;   // pseudo-transient steps for one flip
constexpr double kITol = kStrictITol;   // amps: a junction current this close to its linearisation needs no second solve

std::string lower(std::string s)
{
    for (auto& ch : s) ch = (char)std::tolower((unsigned char)ch);
    return s;
}

// SPICE's junction-voltage limiting: big forward steps are taken on a log scale.
double pnjlim(double vnew, double vold, double vt, double vcrit)
{
    if (vnew > vcrit && std::fabs(vnew - vold) > 2 * vt) {
        if (vold > 0) {
            const double arg = 1 + (vnew - vold) / vt;
            vnew = arg > 0 ? vold + vt * std::log(arg) : vcrit;
        } else {
            vnew = vt * std::log(vnew / vt);
        }
    }
    return vnew;
}

double safeExp(double u) { return std::exp(std::min(u, 80.0)); }

// Op-amp output limiter: linear inside 90% of the range, then a tanh knee into the rails (slope-continuous).
void limiter(double vp, double lo, double hi, double& f, double& df)
{
    const double mid = 0.5 * (lo + hi), half = 0.5 * (hi - lo), k = 0.9;
    const double u = (vp - mid) / half, au = std::fabs(u);
    if (au < k) { f = vp; df = 1; return; }
    const double t = std::tanh((au - k) / (1 - k));
    f = mid + half * (u < 0 ? -1 : 1) * (k + (1 - k) * t);
    df = 1 - t * t;
}
}

bool parseValue(const std::string& t, double& v)
{
    const char* p = t.c_str();
    char* end = nullptr;
    v = std::strtod(p, &end);
    if (end == p) return false;
    const std::string rest = lower(end);
    if (rest.empty()) return true;
    if (rest == "f") v *= 1e-15;
    else if (rest == "p") v *= 1e-12;
    else if (rest == "n") v *= 1e-9;
    else if (rest == "u") v *= 1e-6;
    else if (rest == "k") v *= 1e3;
    else if (rest == "meg") v *= 1e6;
    else return false;                       // includes a bare "m": write "meg" or "u"
    return true;
}

bool netlistValue(std::string_view text, std::string_view name, double& v)
{
    if (name.empty() || !std::strchr("RCLrcl", name[0])) return false;
    std::istringstream in { std::string(text) };
    for (std::string raw; std::getline(in, raw);) {
        std::istringstream ls(raw);
        std::string t[4];
        ls >> t[0] >> t[1] >> t[2] >> t[3];
        if (t[0] == name && !t[3].empty() && t[3][0] != ';') return parseValue(t[3], v);
    }
    return false;
}

bool Circuit::inLinear(double vp) const
{
    const double mid = 0.5 * (ampLo + ampHi), half = 0.5 * (ampHi - ampLo);
    return std::fabs(vp - mid) < 0.9 * half;   // the limiter's linear part (see limiter())
}

int Circuit::nodeIndex(const std::string& name)
{
    if (name == "0") return 0;
    for (size_t i = 1; i < nodeNames.size(); ++i) if (nodeNames[i] == name) return (int)i;
    nodeNames.push_back(name);
    return (int)nodeNames.size() - 1;
}

int Circuit::node(std::string_view name) const
{
    for (size_t i = 0; i < nodeNames.size(); ++i) if (nodeNames[i] == name) return (int)i;
    return -1;
}

int Circuit::source(std::string_view name) const
{
    for (size_t i = 0; i < src.size(); ++i) if (src[i].name == name) return (int)i;
    return -1;
}

double Circuit::value(std::string_view part) const
{
    for (auto& r : res) if (r.name == part) return r.r;
    for (auto& c : cap) if (c.name == part) return c.c;
    for (auto& l : ind) if (l.name == part) return l.l;
    for (auto& q : bjt) if (q.name == part) return q.bf;
    for (auto& d : dio) if (d.name == part) return d.is;
    for (auto& g : inv) if (g.name == part) return g.vth;
    return std::numeric_limits<double>::quiet_NaN();
}

int Circuit::resistor(std::string_view name) const
{
    for (size_t i = 0; i < res.size(); ++i) if (res[i].name == name) return (int)i;
    return -1;
}

// The conductance change goes into g0 and, at the same planned entries, into resetVal (the same additions, so the
// two assemblies stay equal); the stamp base is rebuilt by the next step's setH().
void Circuit::setResistance(int idx, double ohms, Change kind)
{
    if (idx < 0 || idx >= (int)res.size() || !(ohms > 0)) return;
    if (kind == Change::Step) brk = true;
    auto& r = res[idx];
    if (kind == Change::Step || ohms != r.r) period = filled = 0;
    const double dg = 1.0 / ohms - 1.0 / r.r;
    r.r = ohms;
    auto add = [&](int row, int c, double d) {
        const size_t o = (size_t)row * m + c;
        g0[o] += d;
        if (sparseOk) resetVal[(size_t)idxOfOff[o]] += d;
    };
    if (r.a > 0) add(r.a - 1, r.a - 1, dg);
    if (r.b > 0) add(r.b - 1, r.b - 1, dg);
    if (r.a > 0 && r.b > 0) { add(r.a - 1, r.b - 1, -dg); add(r.b - 1, r.a - 1, -dg); }
    stampH = -1;
}

bool Circuit::load(std::string_view netlist, double sr, const std::vector<PartOverride>& ov, std::string* err)
{
    const bool keepKernel = useKernel, keepShortcuts = useShortcuts;   // the caller's switches outlive a load
    const double keepITol = fastITol;
    *this = Circuit();
    useKernel = keepKernel;
    useShortcuts = keepShortcuts;
    fastITol = keepITol;
    h = 1.0 / sr;
    struct { double is = 1e-14, bf = 200, br = 4; } npn, pnp;
    struct { double is = 2.5e-9, n = 1.75; } dm;
    auto fail = [&](int line, const std::string& why) {
        if (err) *err = "line " + std::to_string(line) + ": " + why;
        return false;
    };

    std::istringstream in { std::string(netlist) };
    std::string raw;
    int lineNo = 0;
    while (std::getline(in, raw)) {
        ++lineNo;
        if (const auto c = raw.find(';'); c != std::string::npos) raw.resize(c);
        std::istringstream ls(raw);
        std::vector<std::string> t;
        for (std::string w; ls >> w;) t.push_back(w);
        if (t.empty() || t[0][0] == '*') continue;
        const std::string head = lower(t[0]);
        if (head == ".model") {
            if (t.size() < 2) return fail(lineNo, ".model needs a name");
            const std::string name = t[1];
            for (size_t i = 2; i < t.size(); ++i) {
                const auto eq = t[i].find('=');
                double v;
                if (eq == std::string::npos || !parseValue(t[i].substr(eq + 1), v)) return fail(lineNo, "bad parameter " + t[i]);
                const std::string k = lower(t[i].substr(0, eq));
                bool ok = true;
                if (name == "NPN" || name == "PNP") {
                    auto& md = name == "NPN" ? npn : pnp;
                    if (k == "is") md.is = v; else if (k == "bf") md.bf = v; else if (k == "br") md.br = v; else ok = false;
                } else if (name == "D") {
                    if (k == "is") dm.is = v; else if (k == "n") dm.n = v; else ok = false;
                } else if (name == "OPAMP") {
                    if (k == "a0") ampA0 = v; else if (k == "gbw") ampGbw = v; else if (k == "vlo") ampLo = v; else if (k == "vhi") ampHi = v; else ok = false;
                } else return fail(lineNo, "unknown model " + name);
                if (!ok) return fail(lineNo, "unknown parameter " + k + " for " + name);
            }
            continue;
        }
        double val = 0;
        if (t[0] == "TRIG" || t[0] == "NOISE") {
            const bool trig = t[0] == "TRIG";
            if (t.size() != (trig ? 5u : 4u) || (trig && !parseValue(t[4], val))) return fail(lineNo, "expected " + t[0] + " <name> plus minus" + (trig ? " idleVolts" : ""));
            src.push_back({ t[1], nodeIndex(t[2]), nodeIndex(t[3]), -1, trig ? val : 0.0, !trig });
            continue;
        }
        if (t[0] == "INV") {
            if (t.size() < 4) return fail(lineNo, "expected INV <name> in out vdd=<V> [vth=<V>] [rout=<ohms>]");
            double vdd = -1, vth = -1, rout = 400;
            for (size_t i = 4; i < t.size(); ++i) {
                const auto eq = t[i].find('=');
                double v;
                if (eq == std::string::npos || !parseValue(t[i].substr(eq + 1), v)) return fail(lineNo, "bad parameter " + t[i]);
                const std::string k = lower(t[i].substr(0, eq));
                if (k == "vdd") vdd = v; else if (k == "vth") vth = v; else if (k == "rout") rout = v;
                else return fail(lineNo, "unknown INV parameter " + k);
            }
            if (vdd <= 0) return fail(lineNo, "INV needs vdd=<V>");
            const int drive = nodeIndex("__inv_" + t[1]);
            src.push_back({ "__inv_" + t[1], drive, 0, -1, vdd, false });
            res.push_back({ t[1] + ".rout", drive, nodeIndex(t[3]), rout });
            inv.push_back({ t[1], nodeIndex(t[2]), (int)src.size() - 1, vdd, vth > 0 ? vth : vdd / 2 });
            continue;
        }
        const char kind = (char)std::toupper((unsigned char)t[0][0]);
        switch (kind) {
        case 'R': case 'C': case 'L':
            if ((t.size() != 4 && !(kind == 'L' && t.size() == 5 && t[4].rfind("warp=", 0) == 0 && t[4].size() > 5)) || !parseValue(t[3], val) || val <= 0)
                return fail(lineNo, "expected " + std::string(1, kind) + "<name> a b value" + (kind == 'L' ? " [warp=<Cname>]" : ""));
            if (kind == 'R') res.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), val });
            else if (kind == 'C') cap.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), val });
            else { ind.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), -1, val }); ind.back().line = lineNo; if (t.size() == 5) ind.back().warp = t[4].substr(5); }
            break;
        case 'I':
            if (t.size() != 4 || !parseValue(t[3], val)) return fail(lineNo, "expected I<name> a b amps");
            src.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), -1, val });
            src.back().amps = true;
            break;
        case 'D':
            if ((t.size() != 3 && t.size() != 4) || (t.size() == 4 && t[3] != "D")) return fail(lineNo, "expected D<name> anode cathode [D]");
            dio.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]) });
            break;
        case 'Q':
            if ((t.size() != 5 && t.size() != 6) || (t[4] != "NPN" && t[4] != "PNP")
                || (t.size() == 6 && (t[5].rfind("bf=", 0) != 0 || !parseValue(t[5].substr(3), val) || val <= 0)))
                return fail(lineNo, "expected Q<name> c b e NPN|PNP [bf=<beta>]");
            bjt.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), nodeIndex(t[3]), t[4] == "NPN" ? 1.0 : -1.0 });
            bjt.back().bfOv = t.size() == 6 ? val : -1;
            break;
        case 'V':
            if (t.size() != 4 || !parseValue(t[3], val)) return fail(lineNo, "expected V<name> plus minus volts");
            src.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), -1, val });
            break;
        case 'X':
            if (t.size() != 5 || t[4] != "OPAMP") return fail(lineNo, "expected X<name> inp inn out OPAMP");
            amp.push_back({ t[0], nodeIndex(t[1]), nodeIndex(t[2]), nodeIndex(t[3]), nodeIndex("__pole_" + t[0]), -1 });
            break;
        default:
            return fail(lineNo, "unknown element " + t[0]);
        }
    }

    for (auto& q : bjt) { const auto& md = q.s > 0 ? npn : pnp; q.is = md.is; q.bf = q.bfOv > 0 ? q.bfOv : md.bf; q.br = md.br; }
    for (auto& d : dio) { d.is = dm.is; d.n = dm.n; }
    for (auto& c : cap)                         // a breakpoint's backward Euler (setH's stepMode, step()): topological
        for (const auto& d : dio)
            for (int n : { d.a, d.k }) if (n != 0 && (n == c.a || n == c.b)) c.diode = true;
    for (const auto& o : ov) {
        bool found = false, rcl = false;
        for (auto& r : res) if (r.name == o.name) { r.r = o.value; found = rcl = true; }
        for (auto& c : cap) if (c.name == o.name) { c.c = o.value; found = rcl = true; }
        for (auto& l : ind) if (l.name == o.name) { l.l = o.value; found = rcl = true; }
        for (auto& q : bjt) if (q.name == o.name) { q.bf = o.value; found = true; }
        for (auto& d : dio) if (d.name == o.name) { d.is = o.value; found = true; }
        for (auto& g : inv) if (g.name == o.name) { g.vth = o.value; found = true; }
        if (!found) { if (err) *err = "override " + o.name + ": no such part"; return false; }
        // An R, C or L of 0 or less has no circuit (an L or C of 0 puts a warp's f0 at infinity), as the netlist's own values.
        if (rcl && !(o.value > 0)) { if (err) *err = "override " + o.name + ": value must be > 0"; return false; }
    }
    // Prewarp from the values in use (after overrides), so a tuned tank still rings at 1/(2 pi sqrt(LC)): the trapezoidal rule rings an LC at (fs/pi) atan(pi f0 / fs).
    {
        for (auto& l : ind) {
            if (l.warp.empty()) continue;
            const Cap* c = nullptr;
            for (const auto& q : cap) if (q.name == l.warp) c = &q;
            if (!c) return fail(l.line, "warp: no capacitor " + l.warp);
            const double f0 = 1 / (2 * 3.14159265358979323846 * std::sqrt(l.l * c->c));
            // At or above sr/2 the tangent folds over (k would come out wrong, even > 1): no prewarp can place it.
            if (f0 >= sr / 2)
                return fail(l.line, "warp: " + l.name + " with " + l.warp + " rings at " + std::to_string((long)std::lround(f0))
                            + " Hz, at or above half the sim rate (" + std::to_string((long)std::lround(sr / 2)) + " Hz)");
            const double fw = sr / 3.14159265358979323846 * std::tan(3.14159265358979323846 * f0 / sr);
            l.k = (f0 / fw) * (f0 / fw);
        }
    }
    for (auto& d : dio) d.vc = d.n * kVt * std::log(d.n * kVt / (1.41421356 * d.is));   // pnjlim's critical voltages
    for (auto& q : bjt) q.vc = kVt * std::log(kVt / (1.41421356 * q.is));
    // Op-amp pole: 1 S to ground with a capacitor sets the corner at gbw / a0; the gain stage drives it.
    for (auto& p : amp) {
        res.push_back({ p.name + ".pole_r", p.p, 0, 1.0 });
        cap.push_back({ p.name + ".pole_c", p.p, 0, 1.0 / (2 * 3.14159265358979323846 * ampGbw / ampA0) });
    }

    const int nNodes = (int)nodeNames.size() - 1;
    m = nNodes;
    for (auto& s : src) if (!s.amps) s.row = m++;
    for (auto& p : amp) p.row = m++;
    for (auto& l : ind) l.row = m++;
    for (auto& c : cap) c.geq = 2 * c.c / h;
    for (auto& l : ind) l.req = 2 * l.l * l.k / h;

    // Constant part: resistors, gmin, source and inductor incidence, op-amp gain stages.
    g0.assign((size_t)m * m, 0.0);
    auto at = [&](int r, int c) -> double& { return g0[(size_t)r * m + c]; };
    auto stampG = [&](int na, int nb, double g) {
        if (na > 0) at(na - 1, na - 1) += g;
        if (nb > 0) at(nb - 1, nb - 1) += g;
        if (na > 0 && nb > 0) { at(na - 1, nb - 1) -= g; at(nb - 1, na - 1) -= g; }
    };
    for (int i = 0; i < nNodes; ++i) at(i, i) += kGmin;
    for (auto& r : res) stampG(r.a, r.b, 1.0 / r.r);
    auto stampBranch = [&](int p, int mm, int row) {   // branch current from p through the element into mm
        if (p > 0) { at(p - 1, row) += 1; at(row, p - 1) += 1; }
        if (mm > 0) { at(mm - 1, row) -= 1; at(row, mm - 1) -= 1; }
    };
    for (auto& s : src) if (!s.amps) stampBranch(s.p, s.m, s.row);
    for (auto& l : ind) stampBranch(l.a, l.b, l.row);
    for (auto& p : amp) {
        if (p.inp > 0) at(p.p - 1, p.inp - 1) -= ampA0;
        if (p.inn > 0) at(p.p - 1, p.inn - 1) += ampA0;
        if (p.out > 0) at(p.out - 1, p.row) += 1;   // the output branch current leaves the out node
    }
    a.assign((size_t)m * m, 0.0);
    b.assign(m, 0.0);
    x.assign(m, 0.0);
    xn.assign(m, 0.0);
    xSave.assign(m, 0.0);
    xPrev.assign(m, 0.0);
    jStart.assign(dio.size() + 2 * bjt.size(), 0.0);
    xDc.assign(m, 0.0);
    jDc.assign(dio.size() + 2 * bjt.size(), 0.0);
    full.assign(src.size(), 0.0);
    jSave.assign(dio.size() + 2 * bjt.size(), 0.0);
    flipped.assign(inv.size(), 0);
    piv.assign(m, 0);
    const size_t nSnap = 2 * (size_t)m + 2 * cap.size() + 2 * ind.size() + dio.size() + 2 * bjt.size() + 2 * inv.size() + 3 * src.size() + 1;
    for (auto& r : ring) r.assign(nSnap, 0.0);
    for (auto& r : xHist) r.assign(m, 0.0);
    buildSparse();
    reset();
    return true;
}

void Circuit::assemble(bool dc, bool sparse)
{
    const bool fast = sparse && !dc;            // the constant part, capacitors included, comes from stampBase
    if (sparse) lu = fast ? stampBase : resetVal; // same size: no allocation
    else a = g0;
    std::fill(b.begin(), b.end(), 0.0);
    auto at = [&](int r, int c) -> double& {
        const size_t o = (size_t)r * m + c;
        return sparse ? lu[(size_t)idxOfOff[o]] : a[o];
    };
    for (auto& s : src) {
        if (!s.amps) { b[s.row] = s.v; continue; }
        if (s.p > 0) b[s.p - 1] -= s.v;
        if (s.m > 0) b[s.m - 1] += s.v;
    }
    if (!dc) {
        for (auto& c : cap) {
            const double ieq = c.useBe ? c.geq * c.v : c.geq * c.v + c.i;
            if (c.a > 0) b[c.a - 1] += ieq;
            if (c.b > 0) b[c.b - 1] -= ieq;
            if (fast) continue;
            if (c.a > 0) at(c.a - 1, c.a - 1) += c.geq;
            if (c.b > 0) at(c.b - 1, c.b - 1) += c.geq;
            if (c.a > 0 && c.b > 0) { at(c.a - 1, c.b - 1) -= c.geq; at(c.b - 1, c.a - 1) -= c.geq; }
        }
        // Inductors: v_n - req i_n = -req i_prev - v_prev (trapezoidal), -req i_prev (backward Euler). At DC the
        // row reads v(a) - v(b) = 0.
        for (auto& l : ind) {
            b[l.row] = be ? -l.req * l.i : -l.req * l.i - l.v;
            if (!fast) at(l.row, l.row) -= l.req;
        }
    }
    // A pseudo-transient step (jump()): every node also tied to its value in xSave through ptG.
    if (ptG > 0)
        for (int i = 0; i < (int)nodeNames.size() - 1; ++i) { at(i, i) += ptG; b[(size_t)i] += ptG * xSave[(size_t)i]; }
    // Diodes, linearised at their (limited) junction voltages.
    // A matrix entry: by its precomputed lu index on the sparse path, by position on the dense one.
    auto add = [&](int idx, int r, int c, double val) {
        if (sparse) lu[(size_t)idx] += val;
        else a[(size_t)r * m + c] += val;
    };
    for (size_t di = 0; di < dio.size(); ++di) {
        auto& d = dio[di];
        const int* ix = &dioIdx[4 * di];
        const double nvt = d.n * kVt, e = d.vd == d.kv ? d.ke : safeExp(d.vd / nvt);
        d.e = e;
        const double id = d.is * (e - 1) + kGmin * d.vd, g = d.is * e / nvt + kGmin, ieq = id - g * d.vd;
        if (d.a > 0) { add(ix[0], d.a - 1, d.a - 1, g); b[d.a - 1] -= ieq; }
        if (d.k > 0) { add(ix[1], d.k - 1, d.k - 1, g); b[d.k - 1] += ieq; }
        if (d.a > 0 && d.k > 0) { add(ix[2], d.a - 1, d.k - 1, -g); add(ix[3], d.k - 1, d.a - 1, -g); }
    }
    // Transistors: Ebers-Moll transport model in NPN form; for a PNP every junction voltage and current flips
    // sign, and the node Jacobian comes out the same.
    for (size_t qi = 0; qi < bjt.size(); ++qi) {
        auto& q = bjt[qi];
        const int* qx = &bjtIdx[9 * qi];
        const double ef = q.vbe == q.kbe ? q.keBe : safeExp(q.vbe / kVt), er = q.vbc == q.kbc ? q.keBc : safeExp(q.vbc / kVt);
        q.ef = ef;
        q.er = er;
        const double iF = q.is * (ef - 1), iR = q.is * (er - 1);
        const double gF = q.is * ef / kVt, gR = q.is * er / kVt;
        const double ic = iF - iR * (1 + 1 / q.br) - kGmin * q.vbc;
        const double ib = iF / q.bf + iR / q.br + kGmin * (q.vbe + q.vbc);
        const double dIcBe = gF, dIcBc = -gR * (1 + 1 / q.br) - kGmin;
        const double dIbBe = gF / q.bf + kGmin, dIbBc = gR / q.br + kGmin;
        // Current into each terminal (from its node), and its derivative by (vb, vc, ve).
        const int nd[3] = { q.c, q.b, q.e };
        const double cur[3] = { q.s * ic, q.s * ib, -q.s * (ic + ib) };
        const double jac[3][3] = {
            { dIcBe + dIcBc, -dIcBc, -dIcBe },                                   // collector: d/dvb, d/dvc, d/dve
            { dIbBe + dIbBc, -dIbBc, -dIbBe },                                   // base
            { -(dIcBe + dIcBc + dIbBe + dIbBc), dIcBc + dIbBc, dIcBe + dIbBe },  // emitter
        };
        const int by[3] = { q.b, q.c, q.e };
        const double vby[3] = { v(q.b), v(q.c), v(q.e) };
        // Linearisation point in node voltages consistent with the limited junction voltages.
        const double vbL = vby[0], vcL = vbL - q.s * q.vbc, veL = vbL - q.s * q.vbe;
        const double vlin[3] = { vbL, vcL, veL };
        for (int t = 0; t < 3; ++t) {
            if (nd[t] <= 0) continue;
            double rhs = cur[t];
            for (int k = 0; k < 3; ++k) {
                rhs -= jac[t][k] * vlin[k];
                if (by[k] > 0) add(qx[3 * t + k], nd[t] - 1, by[k] - 1, jac[t][k]);
            }
            b[nd[t] - 1] -= rhs;
        }
        (void)vby;
    }
    // Op-amp outputs: v_out = limit(v_pole), linearised.
    for (size_t pi = 0; pi < amp.size(); ++pi) {
        auto& p = amp[pi];
        double f, df;
        const double vp = v(p.p);
        p.vpLin = vp;
        limiter(vp, ampLo, ampHi, f, df);
        if (p.out > 0) add(ampIdx[2 * pi], p.row, p.out - 1, 1.0);
        add(ampIdx[2 * pi + 1], p.row, p.p - 1, -df);
        b[p.row] = f - df * vp;
    }
}

bool Circuit::luSolve()
{
    ++nFact;
    for (int k = 0; k < m; ++k) {
        int p = k;
        double best = std::fabs(a[(size_t)k * m + k]);
        for (int r = k + 1; r < m; ++r) {
            const double v2 = std::fabs(a[(size_t)r * m + k]);
            if (v2 > best) { best = v2; p = r; }
        }
        if (best < 1e-300) return false;
        if (p != k) {
            for (int c = 0; c < m; ++c) std::swap(a[(size_t)k * m + c], a[(size_t)p * m + c]);
            std::swap(b[k], b[p]);
        }
        const double inv = 1.0 / a[(size_t)k * m + k];
        for (int r = k + 1; r < m; ++r) {
            const double f = a[(size_t)r * m + k] * inv;
            if (f == 0) continue;
            for (int c = k + 1; c < m; ++c) a[(size_t)r * m + c] -= f * a[(size_t)k * m + c];
            b[r] -= f * b[k];
        }
    }
    for (int k = m - 1; k >= 0; --k) {
        double s = b[k];
        for (int c = k + 1; c < m; ++c) s -= a[(size_t)k * m + c] * xn[c];
        xn[k] = s / a[(size_t)k * m + k];
    }
    return true;
}

void Circuit::buildSparse()
{
    sparseOk = false;
    // Structure: the constant part plus every place a capacitor, diode, transistor or op-amp stamps.
    std::vector<char> pat((size_t)m * m, 0);
    for (size_t k = 0; k < g0.size(); ++k) pat[k] = g0[k] != 0;
    auto mark = [&](int r, int c) { if (r >= 0 && c >= 0) pat[(size_t)r * m + c] = 1; };
    auto markPair = [&](int na, int nb) {
        mark(na - 1, na - 1); mark(nb - 1, nb - 1);
        if (na > 0 && nb > 0) { mark(na - 1, nb - 1); mark(nb - 1, na - 1); }
    };
    // Every node's diagonal: jump()'s pseudo-step conductance stamps it, even on a node only sources touch. (g0's
    // gmin already puts it there; this keeps it planned without relying on that.)
    for (int i = 0; i < (int)nodeNames.size() - 1; ++i) mark(i, i);
    for (auto& r : res) markPair(r.a, r.b);       // setResistance() writes these entries
    for (auto& cp : cap) markPair(cp.a, cp.b);
    for (auto& l : ind) mark(l.row, l.row);
    for (auto& d : dio) markPair(d.a, d.k);
    for (auto& q : bjt) for (int r : { q.c, q.b, q.e }) for (int cc : { q.c, q.b, q.e }) if (r > 0 && cc > 0) mark(r - 1, cc - 1);
    for (auto& p : amp) { if (p.out > 0) mark(p.row, p.out - 1); mark(p.row, p.p - 1); }
    // Pair each source's and op-amp's equation row with its node's row.
    std::vector<int> phys(m);
    for (int i = 0; i < m; ++i) phys[i] = i;
    std::vector<char> swapped(m, 0);
    auto pairRows = [&](int nodeRow, int eqRow) {
        if (nodeRow < 0 || swapped[nodeRow] || swapped[eqRow]) return false;
        std::swap(phys[nodeRow], phys[eqRow]);
        swapped[nodeRow] = swapped[eqRow] = 1;
        return true;
    };
    for (auto& s : src) if (!s.amps && !pairRows(s.p > 0 ? s.p - 1 : s.m - 1, s.row)) return;
    for (auto& p : amp) if (!pairRows(p.out - 1, p.row)) return;
    // An inductor's row pairs with a free terminal's; unpaired, its own pivot is -req (zero at DC: the dense
    // fallback solves those).
    for (auto& l : ind) if (!pairRows(l.a - 1, l.row)) pairRows(l.b - 1, l.row);
    // Logical matrix M(r, c) = a[phys[r] * m + c]; its diagonal is structurally nonzero.
    auto pm = [&](int r, int c) { return pat[(size_t)phys[r] * m + c] != 0; };
    for (int i = 0; i < m; ++i) if (!pm(i, i)) return;
    // Minimum-degree order on M + M^T.
    std::vector<std::vector<char>> adj(m, std::vector<char>(m, 0));
    for (int r = 0; r < m; ++r) for (int cc = 0; cc < m; ++cc) if (r != cc && (pm(r, cc) || pm(cc, r))) adj[r][cc] = adj[cc][r] = 1;
    std::vector<char> done(m, 0);
    std::vector<int> order;
    for (int step = 0; step < m; ++step) {
        int best = -1, bestDeg = 1 << 30;
        for (int v = 0; v < m; ++v) {
            if (done[v]) continue;
            int deg = 0;
            for (int u = 0; u < m; ++u) deg += !done[u] && adj[v][u];
            if (deg < bestDeg) { bestDeg = deg; best = v; }
        }
        done[best] = 1;
        order.push_back(best);
        for (int u = 0; u < m; ++u) if (!done[u] && adj[best][u])
            for (int w = 0; w < m; ++w) if (w != u && !done[w] && adj[best][w]) adj[u][w] = adj[w][u] = 1;
    }
    // Filled pattern of B(i, j) = M(order[i], order[j]).
    std::vector<char> f((size_t)m * m, 0);
    for (int i = 0; i < m; ++i) for (int j = 0; j < m; ++j) f[(size_t)i * m + j] = pm(order[i], order[j]);
    for (int k = 0; k < m; ++k)
        for (int i = k + 1; i < m; ++i) if (f[(size_t)i * m + k])
            for (int j = k + 1; j < m; ++j) if (f[(size_t)k * m + j]) f[(size_t)i * m + j] = 1;
    auto off = [&](int i, int j) { return phys[order[i]] * m + order[j]; };
    rowOf.assign(m, 0); col.assign(m, 0); pivOff.assign(m, 0);
    uBegin.assign(m + 1, 0); lBegin.assign(m + 1, 0);
    uCol.clear(); uOff.clear(); lEnt.clear(); lUpd.clear(); resetOff.clear(); resetVal.clear();
    for (int k = 0; k < m; ++k) {
        rowOf[k] = phys[order[k]];
        col[k] = order[k];
        pivOff[k] = off(k, k);
        uBegin[k] = (int)uCol.size();
        for (int j = k + 1; j < m; ++j) if (f[(size_t)k * m + j]) { uCol.push_back(j); uOff.push_back(off(k, j)); }
        lBegin[k] = (int)lEnt.size();
        for (int i = k + 1; i < m; ++i) if (f[(size_t)i * m + k]) {
            lEnt.push_back({ i, off(i, k), (int)lUpd.size() });
            for (int t = uBegin[k]; t < (int)uCol.size(); ++t) lUpd.push_back(off(i, uCol[t]));
        }
    }
    uBegin[m] = (int)uCol.size();
    lBegin[m] = (int)lEnt.size();
    for (int i = 0; i < m; ++i) for (int j = 0; j < m; ++j) if (f[(size_t)i * m + j]) { resetOff.push_back(off(i, j)); resetVal.push_back(g0[off(i, j)]); }
    ys.assign(m, 0.0);
    pinv.assign(m, 0.0);
    std::vector<int>& idxOf = idxOfOff;
    idxOf.assign((size_t)m * m, -1);
    for (size_t k = 0; k < resetOff.size(); ++k) idxOf[(size_t)resetOff[k]] = (int)k;
    // From here on the elimination addresses lu, not the dense matrix.
    for (int& o : pivOff) o = idxOf[(size_t)o];
    for (int& o : uOff) o = idxOf[(size_t)o];
    for (int& o : lUpd) o = idxOf[(size_t)o];
    for (auto& L : lEnt) L.off = idxOf[(size_t)L.off];
    lu.assign(resetOff.size(), 0.0);
    capIdx.assign(cap.size() * 4, -1);
    for (size_t k = 0; k < cap.size(); ++k) {
        const int ca = cap[k].a - 1, cb = cap[k].b - 1;
        if (ca >= 0) capIdx[4 * k] = idxOf[(size_t)ca * m + ca];
        if (cb >= 0) capIdx[4 * k + 1] = idxOf[(size_t)cb * m + cb];
        if (ca >= 0 && cb >= 0) { capIdx[4 * k + 2] = idxOf[(size_t)ca * m + cb]; capIdx[4 * k + 3] = idxOf[(size_t)cb * m + ca]; }
    }
    auto ix = [&](int r, int c) { return r >= 0 && c >= 0 ? idxOf[(size_t)r * m + c] : -1; };
    dioIdx.assign(dio.size() * 4, -1);
    for (size_t k = 0; k < dio.size(); ++k) {
        const int da = dio[k].a - 1, dk = dio[k].k - 1;
        dioIdx[4 * k] = ix(da, da); dioIdx[4 * k + 1] = ix(dk, dk); dioIdx[4 * k + 2] = ix(da, dk); dioIdx[4 * k + 3] = ix(dk, da);
    }
    bjtIdx.assign(bjt.size() * 9, -1);
    for (size_t k = 0; k < bjt.size(); ++k) {
        const int nd[3] = { bjt[k].c, bjt[k].b, bjt[k].e }, by[3] = { bjt[k].b, bjt[k].c, bjt[k].e };
        for (int t = 0; t < 3; ++t) for (int j = 0; j < 3; ++j) bjtIdx[9 * k + 3 * t + j] = ix(nd[t] - 1, by[j] - 1);
    }
    indIdx.assign(ind.size(), -1);
    for (size_t k = 0; k < ind.size(); ++k) indIdx[k] = ix(ind[k].row, ind[k].row);
    ampIdx.assign(amp.size() * 2, -1);
    for (size_t k = 0; k < amp.size(); ++k) { ampIdx[2 * k] = ix(amp[k].row, amp[k].out - 1); ampIdx[2 * k + 1] = ix(amp[k].row, amp[k].p - 1); }
    stampBase.assign(resetOff.size(), 0.0);
    sparseOk = true;
    kernel = findKernel(planSignature());
    stampH = h;
    stampBe = false;
    buildStampBase();
}

bool Circuit::sparseSolve()
{
    ++nFact;
    if (kernel && useKernel) {                  // the same elimination, as generated straight-line code
        if (!kernel->factor(lu.data(), pinv.data())) return false;
        kernel->subst(lu.data(), pinv.data(), b.data(), xn.data());
        return true;
    }
    for (int k = 0; k < m; ++k) {
        const double p = lu[pivOff[k]];
        const int u0 = uBegin[k], nu = uBegin[k + 1] - u0;
        // The fixed order needs no row exchange while each pivot is not tiny beside the rest of its row (scale
        // differs by row: a vanishing step's capacitors sit next to megohm resistors).
        double big = 0;
        for (int t = 0; t < nu; ++t) big = std::max(big, std::fabs(lu[uOff[u0 + t]]));
        if (!(std::fabs(p) >= 1e-12 * big) || p == 0) return false;
        const double inv = 1.0 / p;
        pinv[k] = inv;
        for (int e = lBegin[k]; e < lBegin[k + 1]; ++e) {
            const auto& L = lEnt[e];
            const double fct = lu[L.off] * inv;
            lu[L.off] = fct;
            if (fct == 0) continue;
            const int* upd = &lUpd[L.uBegin];
            for (int t = 0; t < nu; ++t) lu[upd[t]] -= fct * lu[uOff[u0 + t]];
        }
    }
    for (int k = 0; k < m; ++k) ys[k] = b[rowOf[k]];
    for (int k = 0; k < m; ++k) {
        const double yk = ys[k];
        if (yk != 0) for (int e = lBegin[k]; e < lBegin[k + 1]; ++e) ys[lEnt[e].i] -= lu[lEnt[e].off] * yk;
    }
    for (int k = m - 1; k >= 0; --k) {
        double sum = ys[k];
        for (int t = uBegin[k]; t < uBegin[k + 1]; ++t) sum -= lu[uOff[t]] * ys[uCol[t]];
        ys[k] = sum * pinv[k];
    }
    for (int k = 0; k < m; ++k) xn[col[k]] = ys[k];
    return true;
}

bool Circuit::solve(bool dc, int maxIter)
{
    const int nNodes = (int)nodeNames.size() - 1;
    for (int it = 0; it < maxIter; ++it) {
        if (sparseOk && !reference) {
            assemble(dc, true);
            if (!sparseSolve()) { assemble(dc); if (!luSolve()) return false; }
        } else {
            assemble(dc);
            if (!luSolve()) return false;
        }
        double dx = 0;
        for (int i = 0; i < nNodes; ++i) dx = std::max(dx, std::fabs(xn[i] - x[i]));
        x = xn;
        ++nIter;
        bool limited = false;
        double ierr = 0;                         // largest junction current error of the linearisation just used
        // Current of a junction (saturation current is, slope voltage nvt) at v, minus its linearisation at vl.
        // el: exp(vl / nvt), already computed by the assembly that linearised at vl; e2 gets exp(v2 / nvt).
        auto linErr = [](double is, double nvt, double vl, double el, double v2, double& e2) {
            e2 = safeExp(v2 / nvt);
            return std::fabs(is * (e2 - el) - is * el / nvt * (v2 - vl));
        };
        for (auto& d : dio) {
            const double vnew = v(d.a) - v(d.k), vl = pnjlim(vnew, d.vd, d.n * kVt, d.vc);
            limited |= vl != vnew;
            if (!limited && !reference) {
                ierr = std::max(ierr, linErr(d.is, d.n * kVt, d.vd, d.e, vnew, d.ke));
                d.kv = vnew;
            }
            d.vd = vl;
        }
        for (auto& q : bjt) {
            const double be = q.s * (v(q.b) - v(q.e)), bc = q.s * (v(q.b) - v(q.c));
            const double beL = pnjlim(be, q.vbe, kVt, q.vc), bcL = pnjlim(bc, q.vbc, kVt, q.vc);
            limited |= beL != be || bcL != bc;
            if (!limited && !reference) {
                ierr = std::max(ierr, linErr(q.is, kVt, q.vbe, q.ef, be, q.keBe) + 2 * linErr(q.is, kVt, q.vbc, q.er, bc, q.keBc));
                q.kbe = be;
                q.kbc = bc;
            }
            q.vbe = beL; q.vbc = bcL;
        }
        if (dx < kTol && !limited) return true;
        // The linearised solve is already the answer when no junction's current is off by more than kITol (a
        // reverse-biased junction may swing by volts while carrying nothing) and every op-amp stayed linear.
        if (!dc && !reference && !limited && ierr < (useShortcuts ? fastITol : kITol)) {
            bool linear = true;
            for (auto& p : amp) linear = linear && inLinear(p.vpLin) && inLinear(v(p.p));
            if (linear) return true;
        }
    }
    return false;
}

// 4069 gates at reset (no time axis): one disagreeing gate flips per pass.
bool Circuit::invUpdate(bool /*atReset*/)
{
    for (auto& g : inv) {
        if ((v(g.in) < g.vth) == g.high) continue;
        flip(g);
        return true;
    }
    return false;
}

void Circuit::flip(Inv& g)
{
    g.high = !g.high;
    src[g.src].v = src[g.src].level = g.high ? g.vdd : 0.0;
}

// The disagreeing gate whose input crossed its threshold earliest in the step just solved; frac is how far
// before the step's end (0-1). -1 if every gate agrees. A gate that disagrees without a crossing gets the end.
int Circuit::firstCrossing(double& frac) const
{
    int best = -1;
    frac = -1;
    for (size_t i = 0; i < inv.size(); ++i) {
        const auto& g = inv[i];
        const double vin = v(g.in);
        if ((vin < g.vth) == g.high) continue;
        double f = 1e-4;                       // no crossing seen (two edges in one sample): at the step's end
        if ((g.vinPrev < g.vth) != (vin < g.vth) && vin != g.vinPrev) f = (vin - g.vth) / (vin - g.vinPrev);
        if (f > frac) { frac = f; best = (int)i; }
    }
    return best;
}

// Sub-step length hh; backward Euler (after a discontinuity, where the trapezoidal rule would average in the
// capacitor current from before the jump) or trapezoidal. stepMode (a breakpoint's two samples): backward Euler
// for the capacitors that share a node with a diode only, the trapezoidal rule for everything else.
void Circuit::setH(double hh, bool backward, bool stepMode)
{
    be = backward;
    for (auto& c : cap) {
        c.useBe = backward || (stepMode && c.diode);
        c.geq = (c.useBe ? 1 : 2) * c.c / hh;
    }
    for (auto& l : ind) l.req = (be ? 1 : 2) * l.l * l.k / hh;
    if (sparseOk && (hh != stampH || backward != stampBe || stepMode != stampStep)) {
        stampH = hh;
        stampBe = backward;
        stampStep = stepMode;
        buildStampBase();
    }
}

void Circuit::buildStampBase()
{
    // Same order of additions as the full assembly (g0, then each capacitor, then each inductor's own (row,row)),
    // so the sums are identical.
    stampBase = resetVal;
    for (size_t k = 0; k < cap.size(); ++k) {
        const double g = cap[k].geq;
        const int* ix = &capIdx[4 * k];
        if (ix[0] >= 0) stampBase[(size_t)ix[0]] += g;
        if (ix[1] >= 0) stampBase[(size_t)ix[1]] += g;
        if (ix[2] >= 0) stampBase[(size_t)ix[2]] -= g;
        if (ix[3] >= 0) stampBase[(size_t)ix[3]] -= g;
    }
    for (size_t k = 0; k < ind.size(); ++k) stampBase[(size_t)indIdx[k]] -= ind[k].req;
}

uint64_t Circuit::planSignature() const
{
    uint64_t h = 1469598103934665603ull;       // FNV-1a over every array the elimination reads
    auto mix = [&](long long v) { for (int k = 0; k < 8; ++k) { h ^= (uint64_t)((v >> (8 * k)) & 0xff); h *= 1099511628211ull; } };
    mix(m);
    for (const auto* vec : { &rowOf, &col, &pivOff, &uBegin, &uCol, &uOff, &lBegin, &lUpd }) {
        mix((long long)vec->size());
        for (int v2 : *vec) mix(v2);
    }
    for (const auto& L : lEnt) { mix(L.i); mix(L.off); mix(L.uBegin); }
    return h;
}

std::string Circuit::kernelSource(const std::string& id) const
{
    // Exactly sparseSolve()'s generic arithmetic, in the same order, unrolled with fixed positions.
    std::string s = "bool factor_" + id + "(double* lu, double* pinv)\n{\n";
    auto num = [](long long v) { return std::to_string(v); };
    for (int k = 0; k < m; ++k) {
        const int u0 = uBegin[k], nu = uBegin[k + 1] - u0;
        s += "    { // pivot " + num(k) + "\n        const double p = lu[" + num(pivOff[k]) + "];\n        double big = 0;\n";
        for (int t = 0; t < nu; ++t) s += "        big = std::max(big, std::fabs(lu[" + num(uOff[u0 + t]) + "]));\n";
        s += "        if (!(std::fabs(p) >= 1e-12 * big) || p == 0) return false;\n";
        s += "        const double inv = 1.0 / p;\n        pinv[" + num(k) + "] = inv;\n";
        for (int e = lBegin[k]; e < lBegin[k + 1]; ++e) {
            const auto& L = lEnt[e];
            s += "        { const double f = lu[" + num(L.off) + "] * inv; lu[" + num(L.off) + "] = f; if (f != 0) {";
            for (int t = 0; t < nu; ++t) s += " lu[" + num(lUpd[L.uBegin + t]) + "] -= f * lu[" + num(uOff[u0 + t]) + "];";
            s += " } }\n";
        }
        s += "    }\n";
    }
    s += "    return true;\n}\n\n";
    s += "void subst_" + id + "(const double* lu, const double* pinv, const double* b, double* xn)\n{\n";
    s += "    double y[" + num(std::max(m, 1)) + "];\n";
    for (int k = 0; k < m; ++k) s += "    y[" + num(k) + "] = b[" + num(rowOf[k]) + "];\n";
    for (int k = 0; k < m; ++k) {
        if (lBegin[k] == lBegin[k + 1]) continue;
        s += "    { const double yk = y[" + num(k) + "]; if (yk != 0) {";
        for (int e = lBegin[k]; e < lBegin[k + 1]; ++e) s += " y[" + num(lEnt[e].i) + "] -= lu[" + num(lEnt[e].off) + "] * yk;";
        s += " } }\n";
    }
    for (int k = m - 1; k >= 0; --k) {
        s += "    { double sum = y[" + num(k) + "];";
        for (int t = uBegin[k]; t < uBegin[k + 1]; ++t) s += " sum -= lu[" + num(uOff[t]) + "] * y[" + num(uCol[t]) + "];";
        s += " y[" + num(k) + "] = sum * pinv[" + num(k) + "]; }\n";
    }
    for (int k = 0; k < m; ++k) s += "    xn[" + num(col[k]) + "] = y[" + num(k) + "];\n";
    s += "}\n\n";
    return s;
}

bool Circuit::checkAssembly() const
{
    // A test hook: assembles both ways into the working arrays, then puts them back.
    auto* self = const_cast<Circuit*>(this);
    if (!sparseOk) return true;
    const auto keepA = a, keepB = b, keepLu = lu;
    self->assemble(false, true);
    const auto fastLu = lu, fastB = b;
    self->assemble(false, false);
    bool same = true;
    for (size_t k = 0; k < resetOff.size(); ++k) {
        const double x1 = fastLu[k], x2 = a[(size_t)resetOff[k]];
        same = same && std::fabs(x1 - x2) <= 1e-12 * std::max(1.0, std::fabs(x2));
    }
    for (int i = 0; i < m; ++i) same = same && std::fabs(fastB[(size_t)i] - b[(size_t)i]) <= 1e-12 * std::max(1.0, std::fabs(b[(size_t)i]));
    self->a = keepA;
    self->b = keepB;
    self->lu = keepLu;
    return same;
}

// Solves a step of length hh by backward Euler (the trapezoidal rule rings after a jump); if Newton doesn't
// converge, redoes it as two halves, down to depth more halvings (the sources keep their end-of-sample values).
// A step at the last depth that still fails is a regenerative flip (a fold: the branch the circuit was on is
// gone), and jump() finds where it lands. False if that failed too.
bool Circuit::subStep(double hh, int depth)
{
    setH(hh, true);
    saveState();
    bool ok = solve(false, kMaxIter);
    if (!ok && depth == 0) { restoreState(); ok = jump(); }
    if (ok || depth == 0) { capUpdate(); return ok; }
    restoreState();
    const bool first = subStep(hh / 2, depth - 1);
    return subStep(hh / 2, depth - 1) && first;
}

// Pseudo-transient continuation (switched evolution relaxation): Newton on the circuit plus a conductance ptG
// from every node to its last pseudo-step's value, as if each node had a small capacitor, stepping in pseudo-time
// (the capacitors' real time doesn't move) until the pseudo-steps vanish. Each node then sits on the solution the
// flip falls to, the one a real circuit's stray capacitances would carry it to.
// Schedule: every converged pseudo-step at least doubles pseudo-time (ptG at least halves), with SER on top (ptG
// times f/fPrev, the residual's fall) when the residual falls faster. A rising residual still halves ptG, on
// purpose: pseudo-transient continuation converges only if pseudo-time grows without bound (Kelley and Keyes),
// and SER capped at 1 stalls on a flat residual, the ghost of a fold whose old state has only just vanished
// (the ROLLING DRUM's astable as its hold ends: ptG held still, the iterate crawled ~1e-4 V a step and the 400
// ran out). ptG bottoms out at kGmin; a pseudo-step that doesn't converge multiplies it by 4.
// Stop: a pseudo-step under kTol says only that ptG held the nodes still. At a large ptG that also happens on a
// shallow ghost (within ~1e-5 V of a fold, where the plain circuit has no root nearby), so jump() returns only once
// the plain circuit solves from there; when it doesn't, pseudo-time goes on (test_circuit_jump_shallow_ghost).
// Running out of the 400 pseudo-steps is the last resort: false, and the caller commits the iterate as a cap hit.
// Cost: each pseudo-step is one solve(kMaxIter), and the stop check adds up to one plain solve(kMaxIter) more, which
// jumpSteps() doesn't count: up to 400 x 2 x 60 = 48000 Newton iterations a jump. A sample's sub-steps reach 16
// jumps (kSubDepth 4), so its worst case is about 7.7e5 Newton iterations (16 x 48000, plus 33 ordinary solves).
bool Circuit::jump()
{
    double g = 0.1, fPrev = -1;
    const int nNodes = (int)nodeNames.size() - 1;
    for (int k = 0; k < kJumpSteps; ++k) {
        ++nJump;
        saveState();
        ptG = g;
        const bool ok = solve(false, kMaxIter);
        ptG = 0;
        if (!ok) { restoreState(); g *= 4; continue; }
        double d = 0;
        for (int i = 0; i < nNodes; ++i) d = std::max(d, std::fabs(x[(size_t)i] - xSave[(size_t)i]));
        if (d < kTol) {                         // stop when the plain circuit solves, not when the step is small
            saveState();
            if (solve(false, kMaxIter)) return true;
            restoreState();                     // a shallow ghost: keep going in pseudo-time
        }
        const double f = g * d;                 // the plain circuit's largest residual current here
        if (fPrev > 0) g = std::max(g * std::min(0.5, f / fPrev), kGmin);
        fPrev = f;
    }
    return false;
}

void Circuit::capUpdate()
{
    for (auto& c : cap) {
        const double vn = v(c.a) - v(c.b);
        c.i = c.useBe ? c.geq * (vn - c.v) : c.geq * (vn - c.v) - c.i;
        c.v = vn;
    }
    for (auto& l : ind) { l.i = x[l.row]; l.v = v(l.a) - v(l.b); }
}

void Circuit::saveState()
{
    xSave = x;
    for (size_t i = 0; i < dio.size(); ++i) jSave[i] = dio[i].vd;
    for (size_t i = 0; i < bjt.size(); ++i) { jSave[dio.size() + 2 * i] = bjt[i].vbe; jSave[dio.size() + 2 * i + 1] = bjt[i].vbc; }
}

void Circuit::restoreState()
{
    x = xSave;
    for (size_t i = 0; i < dio.size(); ++i) dio[i].vd = jSave[i];
    for (size_t i = 0; i < bjt.size(); ++i) { bjt[i].vbe = jSave[dio.size() + 2 * i]; bjt[i].vbc = jSave[dio.size() + 2 * i + 1]; }
}

// Newton's first guess for this sample: each unknown extrapolated from the last two samples (the junctions
// linearised there), so a smooth signal's first solve is already within tolerance. Not across a jump (a gate edge
// or a trigger line), and never in reference mode. Only the starting point moves; the converged answer doesn't.
// With shortcuts on, a circuit with no capacitors or inductors doesn't extrapolate: it has no state, so its solution
// follows the inputs alone, and starting from the last solution lets it reach a fixed point the skip can hold (the
// extrapolation kept the trigger lines' last bits cycling, every 58 samples after all six rows fell).
bool Circuit::predict()
{
    const bool use = havePrev && !reference && !(useShortcuts && cap.empty() && ind.empty());
    havePrev = true;
    for (size_t i = 0; i < dio.size(); ++i) jStart[i] = dio[i].vd;
    for (size_t i = 0; i < bjt.size(); ++i) { jStart[dio.size() + 2 * i] = bjt[i].vbe; jStart[dio.size() + 2 * i + 1] = bjt[i].vbc; }
    if (!use) { xPrev = x; return false; }
    for (int i = 0; i < m; ++i) { const double xi = x[i]; x[i] = 2 * xi - xPrev[i]; xPrev[i] = xi; }
    for (auto& d : dio) d.vd = pnjlim(v(d.a) - v(d.k), d.vd, d.n * kVt, d.vc);
    for (auto& q : bjt) {
        q.vbe = pnjlim(q.s * (v(q.b) - v(q.e)), q.vbe, kVt, q.vc);
        q.vbc = pnjlim(q.s * (v(q.b) - v(q.c)), q.vbc, kVt, q.vc);
    }
    return true;
}

// Back to the sample's start, before predict(): the last solution, its junctions as they were.
void Circuit::restart()
{
    x = xPrev;
    for (size_t i = 0; i < dio.size(); ++i) dio[i].vd = jStart[i];
    for (size_t i = 0; i < bjt.size(); ++i) { bjt[i].vbe = jStart[dio.size() + 2 * i]; bjt[i].vbc = jStart[dio.size() + 2 * i + 1]; }
}

void Circuit::reset()
{
    period = filled = cool = 0;
    havePrev = false;
    beLeft = 0;
    brk = false;                               // a Step set after reset (the clock's power-up) holds
    for (auto& s : src) if (s.blep) { s.v = s.level; s.corr = 0; }   // a NOISE source starts at its set level
    for (auto& g : inv) { g.high = true; src[g.src].v = src[g.src].level = g.vdd; }
    // Op-amps start mid-rail: from 0 V their limiter would start saturated, with no slope for Newton to follow.
    auto start = [&] {
        std::fill(x.begin(), x.end(), 0.0);
        for (auto& p : amp) { x[p.p - 1] = 0.5 * (ampLo + ampHi); if (p.out > 0) x[p.out - 1] = x[p.p - 1]; }
        for (auto& d : dio) d.vd = 0;
        for (auto& q : bjt) q.vbe = q.vbc = 0;
    };
    // From the last DC solution if there is one (a reset after load()'s own, as a prepare() that changes a source or
    // pot after loading does: a few iterations), else from zero. Not used on a sleeping block's wake.
    if (haveDc) {
        x = xDc;
        for (size_t i = 0; i < dio.size(); ++i) dio[i].vd = jDc[i];
        for (size_t i = 0; i < bjt.size(); ++i) { bjt[i].vbe = jDc[dio.size() + 2 * i]; bjt[i].vbc = jDc[dio.size() + 2 * i + 1]; }
    } else start();
    dcOk = solve(true, 200);
    if (!dcOk) {                                // source stepping
        for (size_t i = 0; i < src.size(); ++i) full[i] = src[i].v;
        start();
        dcOk = true;
        for (int k = 1; k <= 20 && dcOk; ++k) {
            for (size_t i = 0; i < src.size(); ++i) src[i].v = full[i] * k / 20.0;
            dcOk = solve(true, 200);
        }
        for (size_t i = 0; i < src.size(); ++i) src[i].v = full[i];
    }
    // Settle the gates one at a time (all at once, a ring of gates flips in lockstep forever).
    for (int pass = 0; pass < 2 * (int)inv.size() + 1; ++pass) { invUpdate(true); solve(true, 200); }
    for (auto& g : inv) g.vinPrev = v(g.in);
    for (auto& c : cap) { c.v = v(c.a) - v(c.b); c.i = 0; }
    for (auto& l : ind) { l.i = x[l.row]; l.v = 0; }
    if (dcOk) {
        xDc = x;
        for (size_t i = 0; i < dio.size(); ++i) jDc[i] = dio[i].vd;
        for (size_t i = 0; i < bjt.size(); ++i) { jDc[dio.size() + 2 * i] = bjt[i].vbe; jDc[dio.size() + 2 * i + 1] = bjt[i].vbc; }
        haveDc = true;
    }
}

// A 4069 gate switches in nanoseconds. A step in which gates switch is cut at each crossing (found by linear
// interpolation of the gate's input), in time order, so the circuit sees exactly timed edges and its own filters
// do the band-limiting. At each edge the chain of gates it sets off settles at that instant, and the trapezoidal
// rule restarts from the capacitor currents just after the jump.
// A breakpoint (a Change::Step from the caller that switched a source or a resistance; SPICE puts one at a source's
// corner): Newton starts from the last solution, not an extrapolation across the jump, and this sample and the next
// are step mode (setH). A capacitor charged through a junction within one sample keeps, under the trapezoidal rule,
// the charging current as history after the junction turns off, and the next sample doubles its voltage (a metal's
// envelope: 9.5 V became 17.9 V). Backward Euler carries no current over, so the breakpoint's sample and the next use
// it, for the capacitors that share a non-ground node with a D element only (the flag is set at load from the
// netlist's topology). That covers each metal's envelope cap (charged through D605 / D611 / D619) and the caps at the
// voices' input diodes. It would miss a capacitor charged within a sample through a transistor junction alone (a cap
// on an emitter follower's emitter with no diode, a base-coupling cap). The voices built so far charge theirs through
// diodes (the metals' envelope tests hold); a netlist that charges one through a transistor alone needs this rule
// extended. Everything else keeps the trapezoidal rule. Whole-circuit backward Euler (Task 7's first step rule) also damped every
// ringing LC by 1 / sqrt(1 + (w h)^2) a sample: a tank ringing at 34 kHz lost 15 dB in the two samples, at the
// trigger's falling edge too, which is an audible click in a metal's noise body (round 5). The Steps: the clock's
// power-up (Clock::prepare), each row line's TTL edge (Triggers::setRowLines), and a voice's trigger (VoiceBlock::
// setTrigger: the select switch, and the selected line's every change). A sampled signal (the noise line, the voices
// into Output), a pot and an INV gate's drive are not breakpoints. The flag holds until the next step(), so a block that
// slept through a breakpoint takes it on its first step; another one inside the two samples starts them again.
// Everything step() reads that a step can change, in s (sized at load); step() is a deterministic function of this
// state and the inputs. restore() puts a snapshot back.
void Circuit::snapshot(std::vector<double>& s) const
{
    size_t k = 0;
    for (double v : x) s[k++] = v;
    for (double v : xPrev) s[k++] = v;
    for (const auto& c : cap) { s[k++] = c.v; s[k++] = c.i; }
    for (const auto& l : ind) { s[k++] = l.i; s[k++] = l.v; }
    for (const auto& d : dio) s[k++] = d.vd;
    for (const auto& q : bjt) { s[k++] = q.vbe; s[k++] = q.vbc; }
    for (const auto& g : inv) { s[k++] = g.high; s[k++] = g.vinPrev; }
    for (const auto& r : src) { s[k++] = r.v; s[k++] = r.level; s[k++] = r.corr; }
    s[k++] = havePrev;
}

void Circuit::restore(const std::vector<double>& s)
{
    size_t k = 0;
    for (double& v : x) v = s[k++];
    for (double& v : xPrev) v = s[k++];
    for (auto& c : cap) { c.v = s[k++]; c.i = s[k++]; }
    for (auto& l : ind) { l.i = s[k++]; l.v = s[k++]; }
    for (auto& d : dio) d.vd = s[k++];
    for (auto& q : bjt) { q.vbe = s[k++]; q.vbc = s[k++]; }
    for (auto& g : inv) { g.high = s[k++] != 0; g.vinPrev = s[k++]; }
    for (auto& r : src) { r.v = s[k++]; r.level = s[k++]; r.corr = s[k++]; }
    havePrev = s[k++] != 0;
}

// The fixed-point skip (shortcuts on). After each solved step the state goes into a ring. Once it is periodic with a
// period p of at most kMaxPeriod, confirmed over p + 1 steps (period 1: three equal states; the trigger lines' last
// bits cycle with period 2 when low and 8 when high), steps are skipped until an input changes (setSource /
// setResistance to a new value, or any Step) or reset(): each skipped step puts back the state the cycle had there,
// exactly what solving would have given.
void Circuit::step()
{
    if (period > 0 && useShortcuts && !brk && beLeft == 0) {
        ++nSkip;
        if (period > 1) { restore(ring[(size_t)((cycBase + phase) % kRing)]); phase = (phase + 1) % period; }
        return;
    }
    solveStep();
    if (!useShortcuts) return;
    // A cheap gate first: the state holds x, so a step whose x matches none of the last kMaxPeriod can't be periodic.
    // After a miss the next kCool steps aren't checked (a sounding circuit misses every step); a settling one is caught
    // at most kCool steps later. x goes into the history on every checked step and on the last kMaxPeriod steps before
    // one, so a check always sees the kMaxPeriod steps just before it and any period up to kMaxPeriod can be caught.
    // (Recorded on checked steps only, 33 apart after a miss, a cycle was caught only when those covered all its
    // phases: with kMaxPeriod 32, never one of 21-31 distinct states.)
    if (cool > kMaxPeriod) { --cool; return; }
    const size_t xb = x.size() * sizeof(double);
    bool maybe = false;
    if (cool == 0) for (const auto& h : xHist) maybe = maybe || std::memcmp(x.data(), h.data(), xb) == 0;
    xHead = (xHead + 1) % kMaxPeriod;
    std::copy(x.begin(), x.end(), xHist[(size_t)xHead].begin());
    if (cool > 0) { --cool; return; }
    if (!maybe) { filled = 0; cool = kCool; return; }
    head = (head + 1) % kRing;
    snapshot(ring[(size_t)head]);
    filled = std::min(filled + 1, kRing);
    const auto at = [&](int back) -> const std::vector<double>& { return ring[(size_t)((head - back + kRing) % kRing)]; };
    for (int p = 1; p <= kMaxPeriod; ++p) {
        if (filled < 2 * p + 1) break;
        bool same = true;
        for (int j = 0; j <= p && same; ++j) same = std::memcmp(at(j).data(), at(j + p).data(), at(j).size() * sizeof(double)) == 0;
        if (!same) continue;
        period = p;
        cycBase = (head - p + 1 + kRing) % kRing;   // the next step's state, then the rest of the cycle in order
        phase = 0;
        break;
    }
}

void Circuit::solveStep()
{
    if (brk) { beLeft = 2; havePrev = false; brk = false; }
    const bool predicted = predict();
    const bool useBe = beLeft > 0;            // a breakpoint: this sample and the next in step mode (setH)
    if (useBe) --beLeft;
    if (inv.empty()) {
        // Newton from the prediction; if that fails, from the sample's start (where the reference starts); if
        // that fails too (a regenerative flip, say), the sample in backward-Euler sub-steps (subStep).
        setH(h, false, useBe);
        bool ok = solve(false, kMaxIter);
        if (!ok && predicted) { restart(); ok = solve(false, kMaxIter); }
        if (ok) capUpdate();
        else {
            restart();
            if (!subStep(h, kSubDepth)) ++nCap;
            setH(h, false);
        }
    } else {
        double left = 1.0;                       // part of the sample still to solve
        for (int event = 0; event <= (int)inv.size() + 1; ++event) {
            saveState();
            setH(h * left, false, useBe);
            if (!solve(false, kMaxIter)) ++nCap;
            double f;
            const int gi = firstCrossing(f);
            if (gi < 0 || event == (int)inv.size() + 1) { capUpdate(); break; }
            f = std::clamp(f, 1e-4, 1 - 1e-4);
            restoreState();
            setH(h * left * (1 - f), false, useBe);
            if (!solve(false, kMaxIter)) ++nCap;
            capUpdate();
            for (auto& g : inv) g.vinPrev = v(g.in);
            // The chain settles at the edge's instant: a vanishing backward-Euler step holds every capacitor; a
            // gate flipped in this edge can't flip back (its input sits right at its threshold).
            std::fill(flipped.begin(), flipped.end(), 0);
            flip(inv[gi]);
            flipped[gi] = 1;
            setH(h * 1e-6, true);
            saveState();
            for (size_t pass = 0; pass <= inv.size(); ++pass) {
                if (!solve(false, kMaxIter)) ++nCap;
                int next = -1;
                for (size_t k = 0; k < inv.size() && next < 0; ++k)
                    if (!flipped[k] && (v(inv[k].in) < inv[k].vth) != inv[k].high) next = (int)k;
                if (next < 0) break;
                flip(inv[next]);
                flipped[next] = 1;
                restoreState();
            }
            for (auto& c : cap) c.i = c.geq * (v(c.a) - v(c.b) - c.v);
            for (auto& l : ind) l.v = v(l.a) - v(l.b);   // the current holds; the voltage jumps
            restoreState();
            left *= f;
            havePrev = false;
        }
        setH(h, false);
        for (auto& g : inv) g.vinPrev = v(g.in);
    }
    for (auto& s : src) if (s.blep) { s.v = s.level + s.corr; s.corr = 0; }
}

// Band-limited sources run one sample late: s.v is the ideal level one sample ago plus its polyBLEP residual.
// A step of d that happened frac before the next step's time adds d frac^2 / 2 to that (pre-edge) sample and
// -d (1 - frac)^2 / 2 to the following one.
void Circuit::setSource(int idx, double volts, Change kind, double frac)
{
    if (idx < 0 || idx >= (int)src.size()) return;
    if (kind == Change::Step) brk = true;
    auto& s = src[idx];
    if (kind == Change::Step || volts != (s.blep ? s.level : s.v)) period = filled = 0;
    if (!s.blep) { s.v = volts; return; }
    const double d = volts - s.level;
    if (d == 0) return;
    s.v += d * frac * frac / 2;
    s.corr -= d * (1 - frac) * (1 - frac) / 2;
    s.level = volts;
}

} // namespace deeko
