#include "core/canonical_v3.hpp"
#include "core/deterministic_math.hpp"
#include "core/key_domain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace weakkey::v3;

void require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

std::string hex64(double value) {
  std::ostringstream oss;
  oss << std::hex << std::setfill('0') << std::setw(16) << doubleToBits(value);
  return oss.str();
}

void assertNear(double actual, double expected, double tol, const char* label) {
  const double diff = std::abs(actual - expected);
  const double scale = std::max(1.0, std::abs(expected));
  if (!(diff <= tol * scale)) {
    std::ostringstream oss;
    oss << label << ": actual=" << std::setprecision(17) << actual
        << " expected=" << expected << " relErr=" << (diff / scale);
    throw std::runtime_error(oss.str());
  }
}

void testKeyDomain() {
  const KeyDomain d26 = KeyDomain::ascii26();
  const KeyDomain d27 = KeyDomain::shuangpin27();

  require(d26.size() == 26, "ascii26 size");
  require(d26.pairCount() == 676, "ascii26 pairCount");
  require(!d26.includesSemicolon(), "ascii26 no semicolon");

  require(d27.size() == 27, "shuangpin27 size");
  require(d27.pairCount() == 729, "shuangpin27 pairCount");
  require(d27.includesSemicolon(), "shuangpin27 has semicolon");
  require(d26 != d27, "domains distinct");

  for (int i = 0; i < 26; ++i) {
    const char ch = static_cast<char>('a' + i);
    const char32_t sc = U'a' + static_cast<char32_t>(i);
    require(d26.indexOf(ch) == i && d26.indexOf(sc) == i, "d26 a..z index");
    require(d27.indexOf(ch) == i && d27.indexOf(sc) == i, "d27 a..z index");
    require(d26.contains(ch) && d26.isTrackableKey(sc), "d26 contains");
    require(d27.contains(ch) && d27.isTrackableKey(sc), "d27 contains");
    require(d26.scalarAt(i) == sc && d27.scalarAt(i) == sc, "scalarAt a..z");
  }

  require(d26.indexOf(';') == -1 && !d26.contains(';') && !d26.isTrackableKey(U';'),
          "d26 rejects semicolon");
  require(d27.indexOf(';') == 26 && d27.contains(';') && d27.isTrackableKey(U';'),
          "d27 accepts semicolon");
  require(d26.scalarAt(26) == U'\0', "d26 scalarAt(26) invalid");
  require(d27.scalarAt(26) == U';', "d27 scalarAt(26) semicolon");
  require(d26.scalarAt(-1) == U'\0' && d27.scalarAt(27) == U'\0', "scalarAt OOB");

  const std::array<char32_t, 12> invalidKeys = {
      U'A', U'Z', U'0', U'9', U' ', U',', U'.', U'/', U'\n', U'\0', U'\x7f', 0x4E2Du
  };
  for (const char32_t bad : invalidKeys) {
    require(d26.indexOf(bad) == -1 && !d26.contains(bad), "d26 invalid key");
    require(d27.indexOf(bad) == -1 && !d27.contains(bad), "d27 invalid key");
  }

  // Scope matrix
  require(KeyDomain::forScope(Track::En, SchemeId::None) == d26, "en/none -> 26");
  require(KeyDomain::forScope(Track::ZhQuanpin, SchemeId::Quanpin) == d26, "zh-quanpin -> 26");
  require(KeyDomain::forScope(Track::ZhShuangpin, SchemeId::Xiaohe) == d26, "xiaohe -> 26");
  require(KeyDomain::forScope(Track::ZhShuangpin, SchemeId::Ziranma) == d26, "ziranma -> 26");
  require(KeyDomain::forScope(Track::ZhShuangpin, SchemeId::Abc) == d26, "abc -> 26");
  require(KeyDomain::forScope(Track::ZhShuangpin, SchemeId::Microsoft) == d27, "microsoft -> 27");
  require(KeyDomain::forScope(Track::ZhShuangpin, SchemeId::Sogou) == d27, "sogou -> 27");
  require(KeyDomain::forScope(Track::En, SchemeId::Microsoft) == d26, "en ignores scheme");
  require(KeyDomain::forScope("zh-shuangpin", "microsoft") == d27, "string scope microsoft");
  require(KeyDomain::forScope("zh-shuangpin", "sogou") == d27, "string scope sogou");
  require(KeyDomain::forScope("zh-shuangpin", "xiaohe") == d26, "string scope xiaohe");
  require(KeyDomain::forScope("invalid", "microsoft") == d26, "invalid scope fallback");
  require(isTrackableKey(Track::ZhShuangpin, SchemeId::Microsoft, ';'), "free isTrackableKey 27");
  require(!isTrackableKey(Track::ZhShuangpin, SchemeId::Xiaohe, ';'), "free isTrackableKey 26");

  // Full 26x26 and 27x27 pair bijection checks
  for (const KeyDomain& dom : {d26, d27}) {
    const int n = dom.size();
    std::vector<int> seen(static_cast<std::size_t>(n * n), 0);
    for (int i = 0; i < n; ++i) {
      const char32_t a = dom.scalarAt(i);
      for (int j = 0; j < n; ++j) {
        const char32_t b = dom.scalarAt(j);
        const int p = dom.pairIndex(a, b);
        require(p == i * n + j, "pairIndex matches row-major");
        require(dom.pairIndexFromIndices(i, j) == p, "pairIndexFromIndices matches");
        seen[static_cast<std::size_t>(p)] += 1;

        const auto decoded = dom.decodePair(p);
        require(decoded.has_value() && decoded->first == a && decoded->second == b,
                "decodePair roundtrip");
        const auto decodedIdx = dom.decodePairIndices(p);
        require(decodedIdx.has_value() && decodedIdx->first == i && decodedIdx->second == j,
                "decodePairIndices roundtrip");
      }
    }
    for (int count : seen) {
      require(count == 1, "pair bijection covers every slot exactly once");
    }
    require(!dom.decodePair(-1).has_value(), "decodePair(-1) empty");
    require(!dom.decodePair(n * n).has_value(), "decodePair(N*N) empty");
    require(dom.pairIndexFromIndices(-1, 0) == -1 && dom.pairIndexFromIndices(0, n) == -1,
            "pairIndexFromIndices OOB");
  }
  require(d26.pairIndex('a', ';') == -1 && d26.pairIndex(';', 'a') == -1, "d26 pair rejects ;");
  require(d27.pairIndex('a', ';') == 26 && d27.pairIndex(';', 'a') == 26 * 27, "d27 pair ;");

  // Stable UnitId separated from compact domain index
  const std::uint32_t stableBA = packStablePairId('b', 'a');
  require(stableBA == ((static_cast<std::uint32_t>('b') << 12) | static_cast<std::uint32_t>('a')),
          "packStablePairId bit layout");
  require(d26.pairIndex('b', 'a') == 26 && d27.pairIndex('b', 'a') == 27,
          "compact pairIndex differs between 26 and 27");
  const auto [ua, ub] = unpackStablePairId(stableBA);
  require(ua == static_cast<std::uint32_t>('b') && ub == static_cast<std::uint32_t>('a'),
          "unpackStablePairId roundtrip");

  const std::array<UnitKind, 8> kinds = {
      UnitKind::Key, UnitKind::Bigram, UnitKind::Initial, UnitKind::Final,
      UnitKind::Syllable, UnitKind::KeySlot, UnitKind::SpPair, UnitKind::CrossChar
  };
  for (const UnitKind kind : kinds) {
    const std::uint32_t uid = packUnitId(kind, stableBA);
    require(unpackUnitKind(uid) == kind, "unpackUnitKind roundtrip");
    require(unpackUnitValue(uid) == stableBA, "unpackUnitValue roundtrip");
  }
}

void testDecayBits11() {
  require(doubleToBits(decayByKeystrokes(-100)) == 0x3ff0000000000000ULL, "decay(-100) == 1.0");
  require(doubleToBits(decayByKeystrokes(0)) == 0x3ff0000000000000ULL, "decay(0) == 1.0");
  require(doubleToBits(decayByKeystrokes(1600)) == 0x3fe0000000000000ULL, "decay(1600) == 0.5");
  require(doubleToBits(decayByKeystrokes(3200)) == 0x3fd0000000000000ULL, "decay(3200) == 0.25");
  require(doubleToBits(decayByKeystrokes(4800)) == 0x3fc0000000000000ULL, "decay(4800) == 0.125");
  require(doubleToBits(decayByKeystrokes(1719999)) == 0x0000000000000001ULL, "decay subnormal min");
  require(doubleToBits(decayByKeystrokes(1720000)) == 0x0000000000000000ULL, "decay underflow +0");
  require(doubleToBits(decayByKeystrokes(10000000)) == 0x0000000000000000ULL, "decay huge +0");

  double prev = 1.0;
  for (std::int64_t age = 1; age <= 5000; ++age) {
    const double actual = decayByKeystrokes(age);
    const double expected = std::pow(2.0, -static_cast<double>(age) / 1600.0);
    assertNear(actual, expected, 1e-13, "decayByKeystrokes accuracy");
    require(actual <= prev, "decayByKeystrokes monotone");
    prev = actual;
  }
  for (const std::int64_t age : {16000LL, 80000LL, 500000LL, 1600000LL, 1635200LL, 1636800LL}) {
    const double actual = decayByKeystrokes(age);
    const double expected = std::pow(2.0, -static_cast<double>(age) / 1600.0);
    assertNear(actual, expected, 1e-13, "decayByKeystrokes large accuracy");
  }
}

void testLogAndExp() {
  // Exact zero normalization
  require(doubleToBits(logBounded(1.0)) == 0x0000000000000000ULL, "logBounded(1.0) == +0.0");
  require(doubleToBits(expBounded(0.0)) == 0x3ff0000000000000ULL, "expBounded(0.0) == 1.0");
  require(doubleToBits(expBounded(-0.0)) == 0x3ff0000000000000ULL, "expBounded(-0.0) == 1.0");
  require(doubleToBits(expm1Bounded(0.0)) == 0x0000000000000000ULL, "expm1Bounded(0.0) == +0.0");
  require(doubleToBits(expm1Bounded(-0.0)) == 0x0000000000000000ULL, "expm1Bounded(-0.0) == +0.0");

  // Clamping behavior
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  require(doubleToBits(logLatency(-10.0)) == doubleToBits(logBounded(20.0)), "logLatency clamp low");
  require(doubleToBits(logLatency(0.0)) == doubleToBits(logBounded(20.0)), "logLatency(0) clamp");
  require(doubleToBits(logLatency(nan)) == doubleToBits(logBounded(20.0)), "logLatency(NaN) clamp");
  require(doubleToBits(logLatency(-inf)) == doubleToBits(logBounded(20.0)), "logLatency(-Inf)");
  require(doubleToBits(logLatency(5000.0)) == doubleToBits(logBounded(2000.0)), "logLatency high");
  require(doubleToBits(logLatency(inf)) == doubleToBits(logBounded(2000.0)), "logLatency(+Inf)");

  require(doubleToBits(expBounded(-25.0)) == doubleToBits(expBounded(-20.0)), "exp clamp low");
  require(doubleToBits(expBounded(25.0)) == doubleToBits(expBounded(20.0)), "exp clamp high");
  require(doubleToBits(expBounded(-inf)) == doubleToBits(expBounded(-20.0)), "exp(-Inf)");
  require(doubleToBits(expBounded(inf)) == doubleToBits(expBounded(20.0)), "exp(+Inf)");
  require(doubleToBits(expBounded(nan)) == 0x3ff0000000000000ULL, "exp(NaN) == 1.0");
  require(doubleToBits(expm1Bounded(nan)) == 0x0000000000000000ULL, "expm1(NaN) == +0.0");

  // logLatency dense sweep [20, 2000]
  for (int i = 40; i <= 4000; ++i) {
    const double ms = static_cast<double>(i) * 0.5;
    assertNear(logLatency(ms), std::log(ms), 1e-13, "logLatency accuracy");
  }

  // logBounded wide sweep including sqrt(2) and near-1 boundaries
  const std::array<double, 18> logProbe = {
      1e-18, 1e-12, 1e-6, 0.25, 0.5, 0.7071067811865475, 0.7071067811865476,
      0.999999999999, 1.0, 1.000000000001, 1.414213562373095, 1.4142135623730951,
      2.0, 2.718281828459045, 20.0, 2000.0, 1e9, 1e18
  };
  for (const double x : logProbe) {
    assertNear(logBounded(x), std::log(x), 1e-13, "logBounded accuracy");
  }

  // expBounded & expm1Bounded dense sweep [-20, 20] + near-zero cancellation
  for (int i = -400; i <= 400; ++i) {
    const double x = static_cast<double>(i) * 0.05;
    assertNear(expBounded(x), std::exp(x), 1e-13, "expBounded accuracy");
    assertNear(expm1Bounded(x), std::expm1(x), 1e-13, "expm1Bounded accuracy");
    assertNear(logBounded(expBounded(x)), x, 1e-13, "log(exp(x)) roundtrip");
  }
  const std::array<double, 16> nearZero = {
      -1e-15, -1e-12, -1e-9, -1e-6, -1e-3, -0.34657359027997264, -0.3465735902799727, -0.5,
      1e-15, 1e-12, 1e-9, 1e-6, 1e-3, 0.34657359027997264, 0.3465735902799727, 0.5
  };
  for (const double x : nearZero) {
    assertNear(expBounded(x), std::exp(x), 1e-13, "expBounded near-zero/boundary");
    const double actual = expm1Bounded(x);
    const double expected = std::expm1(x);
    const double rel = std::abs(actual - expected) / std::abs(expected);
    require(rel < 1e-13, "expm1Bounded relative accuracy near zero");
  }
}

void testLcg32() {
  Lcg32 rng(42u);
  require(rng.state() == 42u, "Lcg32 initial state");
  const std::uint32_t first = rng.nextUint32();
  require(first == (42u * 1664525u + 1013904223u), "Lcg32 recurrence step 1");
  const std::uint32_t second = rng.nextUint32();
  require(second == (first * 1664525u + 1013904223u), "Lcg32 recurrence step 2");

  Lcg32 fRng(123456789u);
  for (int i = 0; i < 10000; ++i) {
    const double f = fRng.nextFloat();
    require(f >= 0.0 && f < 1.0, "Lcg32 nextFloat in [0, 1)");
  }

  Lcg32 iRng(987654321u);
  require(iRng.nextInt(0) == 0 && iRng.nextInt(-10) == 0, "Lcg32 non-positive bound");
  for (int i = 0; i < 1000; ++i) {
    const int v = iRng.nextInt(27);
    require(v >= 0 && v < 27, "Lcg32 nextInt(27) in range");
  }

  std::array<int, 27> a{};
  std::array<int, 27> b{};
  for (int i = 0; i < 27; ++i) {
    a[static_cast<std::size_t>(i)] = i;
    b[static_cast<std::size_t>(i)] = i;
  }
  Lcg32 s1(20260301u);
  Lcg32 s2(20260301u);
  s1.shuffle(a);
  s2.shuffle(b);
  require(a == b, "Lcg32 shuffle deterministic");
  std::sort(a.begin(), a.end());
  for (int i = 0; i < 27; ++i) {
    require(a[static_cast<std::size_t>(i)] == i, "Lcg32 shuffle preserves all elements");
  }
}

void dumpParity() {
  std::cout << "SPEC_HASH " << kMathSpecHash << "\n";

  // 1. KeyDomain scopes & full 26/27 pair tables
  const std::array<std::pair<const char*, const char*>, 8> scopes = {{
      {"en", "none"},
      {"zh-quanpin", "quanpin"},
      {"zh-shuangpin", "xiaohe"},
      {"zh-shuangpin", "ziranma"},
      {"zh-shuangpin", "microsoft"},
      {"zh-shuangpin", "sogou"},
      {"zh-shuangpin", "abc"},
      {"en", "microsoft"},
  }};
  for (const auto& [tr, sc] : scopes) {
    const KeyDomain d = KeyDomain::forScope(tr, sc);
    std::cout << "SCOPE " << tr << " " << sc << " " << d.size() << " " << d.pairCount()
              << " " << (d.includesSemicolon() ? 1 : 0) << " " << d.indexOf(';') << "\n";
  }

  for (const KeyDomain& dom : {KeyDomain::ascii26(), KeyDomain::shuangpin27()}) {
    const int n = dom.size();
    for (int i = 0; i < n; ++i) {
      const char32_t a = dom.scalarAt(i);
      for (int j = 0; j < n; ++j) {
        const char32_t b = dom.scalarAt(j);
        const int p = dom.pairIndex(a, b);
        const auto dec = dom.decodePair(p);
        const std::uint32_t stable = packStablePairId(a, b);
        const std::uint32_t uid = packUnitId(UnitKind::Bigram, stable);
        std::cout << "PAIR " << n << " " << p << " " << static_cast<char>(dec->first)
                  << static_cast<char>(dec->second) << " " << stable << " " << uid << "\n";
      }
    }
  }

  // 2. DecayBits11
  const std::vector<std::int64_t> decayAges = {
      -5, 0, 1, 2, 3, 7, 15, 31, 63, 127, 255, 511, 1023, 1024, 1535, 1599, 1600, 1601,
      2399, 3199, 3200, 4800, 16000, 80000, 1635200, 1636800, 1718400, 1719999, 1720000, 9999999
  };
  for (const std::int64_t age : decayAges) {
    std::cout << "DECAY " << age << " " << hex64(decayByKeystrokes(age)) << "\n";
  }
  for (std::int64_t age = 0; age < 1600; age += 13) {
    std::cout << "DECAY_SWEEP " << age << " " << hex64(decayByKeystrokes(age)) << "\n";
  }

  // 3. logLatency & logBounded
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  const std::array<double, 12> latInputs = {
      -100.0, 0.0, 19.999, 20.0, 20.001, 123.456, 190.0, 450.5, 1999.999, 2000.0, 5000.0, inf
  };
  for (std::size_t i = 0; i < latInputs.size(); ++i) {
    std::cout << "LOGLAT " << i << " " << hex64(logLatency(latInputs[i])) << "\n";
  }
  std::cout << "LOGLAT_NAN " << hex64(logLatency(nan)) << "\n";
  std::cout << "LOGLAT_NINF " << hex64(logLatency(-inf)) << "\n";

  const std::array<double, 20> logInputs = {
      -1.0, 0.0, 1e-25, 1e-18, 1e-12, 1e-6, 0.5, 0.7071067811865475, 0.7071067811865476,
      0.999999999999, 1.0, 1.000000000001, 1.414213562373095, 1.4142135623730951,
      2.0, 20.0, 2000.0, 1e9, 1e18, 1e30
  };
  for (std::size_t i = 0; i < logInputs.size(); ++i) {
    std::cout << "LOGB " << i << " " << hex64(logBounded(logInputs[i])) << "\n";
  }
  std::cout << "LOGB_NAN " << hex64(logBounded(nan)) << "\n";

  // 4. expBounded & expm1Bounded
  for (int i = -210; i <= 210; ++i) {
    const double x = static_cast<double>(i) * 0.1;
    std::cout << "EXP " << i << " " << hex64(expBounded(x)) << " "
              << hex64(expm1Bounded(x)) << "\n";
  }
  const std::array<double, 15> expSpecial = {
      -inf, -20.0, -0.3465735902799727, -0.34657359027997264, -1e-6, -1e-12, -1e-15,
      -0.0, 0.0, 1e-15, 1e-12, 1e-6, 0.34657359027997264, 0.3465735902799727, inf
  };
  for (std::size_t i = 0; i < expSpecial.size(); ++i) {
    std::cout << "EXP_SP " << i << " " << hex64(expBounded(expSpecial[i])) << " "
              << hex64(expm1Bounded(expSpecial[i])) << "\n";
  }
  std::cout << "EXP_NAN " << hex64(expBounded(nan)) << " " << hex64(expm1Bounded(nan)) << "\n";

  // 5. Lcg32 10,000 steps + shuffles
  Lcg32 rng(0x13579BDFu);
  for (int step = 0; step < 10000; ++step) {
    const std::uint32_t u = rng.nextUint32();
    const double f = rng.nextFloat();
    const int k = rng.nextInt(27);
    std::cout << "LCG " << step << " " << u << " " << hex64(f) << " " << k << "\n";
  }

  for (const std::uint32_t seed : {0u, 1u, 42u, 0xDEADBEEFu}) {
    Lcg32 sRng(seed);
    std::vector<int> v26(26);
    std::vector<int> v27(27);
    for (int i = 0; i < 26; ++i) v26[static_cast<std::size_t>(i)] = i;
    for (int i = 0; i < 27; ++i) v27[static_cast<std::size_t>(i)] = i;
    sRng.shuffle(v26);
    sRng.shuffle(v27);
    std::cout << "SHUF26 " << seed;
    for (int x : v26) std::cout << " " << x;
    std::cout << "\nSHUF27 " << seed;
    for (int x : v27) std::cout << " " << x;
    std::cout << "\n";
  }
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc >= 2 && std::string_view(argv[1]) == "--dump-parity") {
      dumpParity();
      return 0;
    }
    testKeyDomain();
    testDecayBits11();
    testLogAndExp();
    testLcg32();
    std::cout << "test_math_and_domain: ALL PASSED\n";
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << "test_math_and_domain FAILED: " << ex.what() << "\n";
    return 1;
  }
}
