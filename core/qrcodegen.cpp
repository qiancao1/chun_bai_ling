#include "qrcodegen.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>

// ============================================================================
//  核心算法（纯标准库，不依赖 Qt）
// ============================================================================

namespace {

constexpr int kMaxVersion = 9;

struct BlockSpec {
    int blocks;      // 块数
    int dataLen;     // 每块数据码字
    int eccLen;      // 每块纠错码字
};

// 版本 -> (块数, 每块数据码字, 每块纠错码字)，纠错等级 L
const BlockSpec kBlocks[kMaxVersion + 1] = {
    {0, 0, 0},          // 下标 0 占位，版本从 1 开始
    {1, 19, 7},
    {1, 34, 10},
    {1, 55, 15},
    {1, 80, 20},
    {1, 108, 26},
    {2, 68, 18},
    {2, 78, 20},
    {2, 97, 24},
    {2, 116, 30},
};

// 校正图案中心坐标（版本 1 没有）
const int kAlignPos[kMaxVersion + 1][3] = {
    {0, 0, 0},
    {0, 0, 0},
    {6, 18, 0}, {6, 22, 0}, {6, 26, 0}, {6, 30, 0},
    {6, 34, 0}, {6, 22, 38}, {6, 24, 42}, {6, 26, 46},
};
const int kAlignCnt[kMaxVersion + 1] = {0, 0, 2, 2, 2, 2, 2, 3, 3, 3};

inline int dataCw(int version) {
    return kBlocks[version].blocks * kBlocks[version].dataLen;
}

// ---------------------------- GF(256) ----------------------------

struct GfTables {
    int exp[512];
    int logv[256];

    GfTables() {
        std::memset(exp, 0, sizeof(exp));
        std::memset(logv, 0, sizeof(logv));
        int x = 1;
        for (int i = 0; i < 255; ++i) {
            exp[i] = x;
            logv[x] = i;
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;      // 本原多项式 x^8+x^4+x^3+x^2+1
        }
        for (int i = 255; i < 512; ++i) exp[i] = exp[i - 255];
    }
};

const GfTables &gf() {
    static const GfTables t;                // C++11 起局部 static 初始化线程安全
    return t;
}

inline int gfMul(int a, int b) {
    if (a == 0 || b == 0) return 0;
    const GfTables &t = gf();
    return t.exp[t.logv[a] + t.logv[b]];    // logv 最大 254，相加 <= 508 < 512
}

// ---------------------------- Reed-Solomon ----------------------------

std::vector<int> rsGen(int nsym) {
    std::vector<int> g(1, 1);
    for (int i = 0; i < nsym; ++i) {
        std::vector<int> ng(g.size() + 1, 0);
        for (size_t j = 0; j < g.size(); ++j) {
            ng[j] ^= g[j];
            ng[j + 1] ^= gfMul(g[j], gf().exp[i]);
        }
        g.swap(ng);
    }
    return g;
}

std::vector<int> rsEcc(const std::vector<int> &data, int nsym) {
    const std::vector<int> g = rsGen(nsym);
    std::vector<int> msg(data);
    msg.resize(data.size() + size_t(nsym), 0);
    for (size_t i = 0; i < data.size(); ++i) {
        const int coef = msg[i];
        if (!coef) continue;
        for (size_t j = 0; j < g.size(); ++j)
            msg[i + j] ^= gfMul(g[j], coef);
    }
    return std::vector<int>(msg.begin() + long(data.size()), msg.end());
}

// ---------------------------- 数据编码 ----------------------------

int pickVersion(int nbytes) {
    const int need = 12 + nbytes * 8;       // 4bit 模式 + 8bit 长度 + 数据
    for (int v = 1; v <= kMaxVersion; ++v)
        if (need <= dataCw(v) * 8) return v;
    return 0;                               // 太长，本实现不支持
}

std::vector<int> encodeData(const std::string &raw, int version) {
    std::vector<int> bits;
    bits.reserve(size_t(dataCw(version)) * 8);

    auto put = [&bits](int val, int n) {
        for (int i = n - 1; i >= 0; --i) bits.push_back((val >> i) & 1);
    };

    put(0x4, 4);                            // 0100 = 字节模式
    put(int(raw.size()), 8);                // 版本 1~9 用 8 位长度
    for (size_t i = 0; i < raw.size(); ++i)
        put(uint8_t(raw[i]), 8);

    const int cap = dataCw(version) * 8;
    const int term = std::min(4, std::max(0, cap - int(bits.size())));
    for (int i = 0; i < term; ++i) bits.push_back(0);
    while (bits.size() % 8) bits.push_back(0);

    std::vector<int> cw;
    cw.reserve(bits.size() / 8);
    for (size_t i = 0; i + 8 <= bits.size(); i += 8) {
        int v = 0;
        for (size_t j = 0; j < 8; ++j) v = (v << 1) | bits[i + j];
        cw.push_back(v);
    }

    static const int kPads[2] = {0xEC, 0x11};
    for (int k = 0; int(cw.size()) < dataCw(version); ++k)
        cw.push_back(kPads[k % 2]);
    return cw;
}

std::vector<int> interleave(const std::vector<int> &cw, int version) {
    const BlockSpec &s = kBlocks[version];
    std::vector<std::vector<int>> blocks, eccs;
    blocks.reserve(size_t(s.blocks));
    eccs.reserve(size_t(s.blocks));

    for (int i = 0; i < s.blocks; ++i) {
        std::vector<int> b(cw.begin() + long(i * s.dataLen),
                           cw.begin() + long((i + 1) * s.dataLen));
        eccs.push_back(rsEcc(b, s.eccLen));
        blocks.push_back(std::move(b));
    }

    std::vector<int> out;
    out.reserve(size_t(s.blocks) * size_t(s.dataLen + s.eccLen));
    for (int i = 0; i < s.dataLen; ++i)
        for (int b = 0; b < s.blocks; ++b) out.push_back(blocks[size_t(b)][size_t(i)]);
    for (int i = 0; i < s.eccLen; ++i)
        for (int e = 0; e < s.blocks; ++e) out.push_back(eccs[size_t(e)][size_t(i)]);
    return out;
}

// ---------------------------- 矩阵 ----------------------------

// 格式信息：纠错等级 L(01) + 掩码号，BCH(15,5) 编码后异或 0x5412
int formatBits(int mask) {
    const int data = (1 << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return ((data << 10) | rem) ^ 0x5412;
}

// 版本信息：BCH(18,6)，只有 v>=7 才写
int versionBits(int version) {
    int rem = version;
    for (int i = 0; i < 12; ++i) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    return (version << 12) | rem;
}

struct Grid {
    int size = 0;
    std::vector<uint8_t> cell;      // 1 = 黑，0 = 白
    std::vector<uint8_t> func;      // 1 = 功能图案（不参与掩码、不填数据）

    Grid() = default;
    explicit Grid(int n)
        : size(n), cell(size_t(n) * size_t(n), 0), func(size_t(n) * size_t(n), 0) {}

    inline uint8_t at(int r, int c) const { return cell[size_t(r) * size_t(size) + size_t(c)]; }
    inline void set(int r, int c, uint8_t v) { cell[size_t(r) * size_t(size) + size_t(c)] = v; }
    inline bool isFunc(int r, int c) const {
        return func[size_t(r) * size_t(size) + size_t(c)] != 0;
    }
};

void setFunc(Grid &g, int r, int c, int v) {
    if (r < 0 || c < 0 || r >= g.size || c >= g.size) return;
    g.set(r, c, uint8_t(v ? 1 : 0));
    g.func[size_t(r) * size_t(g.size) + size_t(c)] = 1;
}

void drawFunction(Grid &g, int version) {
    const int size = g.size;

    // 三个定位图案（7x7）+ 分隔符（外面一圈白）
    const int corners[3][2] = {{0, 0}, {0, size - 7}, {size - 7, 0}};
    for (const auto &cr : corners) {
        for (int i = -1; i <= 7; ++i) {
            for (int j = -1; j <= 7; ++j) {
                const bool inside = (i >= 0 && i <= 6 && j >= 0 && j <= 6);
                int v = 0;
                if (inside) {
                    const bool ring = (i == 0 || i == 6 || j == 0 || j == 6);
                    const bool core = (i >= 2 && i <= 4 && j >= 2 && j <= 4);
                    v = (ring || core) ? 1 : 0;
                }
                setFunc(g, cr[0] + i, cr[1] + j, v);
            }
        }
    }

    // 定时图案（第 6 行 / 第 6 列交替黑白）
    for (int i = 8; i < size - 8; ++i) {
        const int v = (i % 2 == 0) ? 1 : 0;
        setFunc(g, 6, i, v);
        setFunc(g, i, 6, v);
    }

    // 校正图案（5x5）
    const int *pos = kAlignPos[version];
    for (int a = 0; a < kAlignCnt[version]; ++a) {
        for (int b = 0; b < kAlignCnt[version]; ++b) {
            const int r = pos[a], c = pos[b];
            // 与定位图案重叠的三个角跳过
            if ((r == 6 && c == 6) || (r == 6 && c == size - 7) || (r == size - 7 && c == 6))
                continue;
            for (int i = -2; i <= 2; ++i) {
                for (int j = -2; j <= 2; ++j) {
                    const int m = std::max(std::abs(i), std::abs(j));
                    setFunc(g, r + i, c + j, m != 1 ? 1 : 0);
                }
            }
        }
    }

    // 预留格式信息区（先占位，最后按掩码写真实值）
    // 注意跳过 (8,6) 和 (6,8)：这两个格子属于定时图案，不能被清 0
    for (int i = 0; i < 9; ++i) {
        if (i == 6) continue;
        setFunc(g, 8, i, 0);
        setFunc(g, i, 8, 0);
    }
    for (int i = 0; i < 8; ++i) setFunc(g, 8, size - 1 - i, 0);
    for (int i = 0; i < 7; ++i) setFunc(g, size - 1 - i, 8, 0);
    setFunc(g, size - 8, 8, 1);                 // 固定黑点

    // 版本信息（v>=7）
    if (version >= 7) {
        const int bits = versionBits(version);
        for (int i = 0; i < 18; ++i) {
            const int bit = (bits >> i) & 1;
            const int a = size - 11 + i % 3;
            const int b = i / 3;
            setFunc(g, b, a, bit);
            setFunc(g, a, b, bit);
        }
    }
}

// 按「从右下角往上、两列一组」的蛇形顺序把数据位填进去
void placeData(Grid &g, const std::vector<int> &bits) {
    const int size = g.size;
    size_t idx = 0;
    bool upward = true;

    for (int col = size - 1; col > 0; col -= 2) {
        if (col == 6) --col;                    // 跳过定时图案那一列
        for (int i = 0; i < size; ++i) {
            const int row = upward ? (size - 1 - i) : i;
            for (int k = 0; k < 2; ++k) {
                const int c = col - k;
                if (g.isFunc(row, c)) continue;
                g.set(row, c, uint8_t(idx < bits.size() ? bits[idx] : 0));
                ++idx;
            }
        }
        upward = !upward;
    }
}

bool maskFn(int mask, int r, int c) {
    switch (mask) {
    case 0: return (r + c) % 2 == 0;
    case 1: return r % 2 == 0;
    case 2: return c % 3 == 0;
    case 3: return (r + c) % 3 == 0;
    case 4: return (c / 3 + r / 2) % 2 == 0;
    case 5: return (c * r) % 2 + (c * r) % 3 == 0;
    case 6: return ((c * r) % 2 + (c * r) % 3) % 2 == 0;
    default: return ((r + c) % 2 + (c * r) % 3) % 2 == 0;
    }
}

void applyMask(Grid &g, int mask) {
    for (int r = 0; r < g.size; ++r)
        for (int c = 0; c < g.size; ++c)
            if (!g.isFunc(r, c) && maskFn(mask, r, c))
                g.set(r, c, uint8_t(g.at(r, c) ^ 1));
}

// 4 条 penalty 规则，分数越低越好（选掩码用）
int penalty(const Grid &g) {
    const int size = g.size;
    int score = 0;

    static const int kPat[7] = {1, 0, 1, 1, 1, 0, 1};

    // 逐行 + 逐列（规则 1 连续同色 / 规则 3 的 1011101 前后带白）
    std::vector<int> line;
    line.resize(size_t(size));              // 不能写成 line(size_t(size))，会被当成函数声明
    for (int pass = 0; pass < 2; ++pass) {
        for (int n = 0; n < size; ++n) {
            for (int i = 0; i < size; ++i)
                line[size_t(i)] = pass == 0 ? g.at(n, i) : g.at(i, n);

            // 规则 1：连续 5 个以上同色
            int run = 1;
            for (int i = 1; i < size; ++i) {
                if (line[size_t(i)] == line[size_t(i - 1)]) {
                    ++run;
                } else {
                    if (run >= 5) score += 3 + (run - 5);
                    run = 1;
                }
            }
            if (run >= 5) score += 3 + (run - 5);

            // 规则 3：1011101 + 4 个白（两个方向各算一次）
            for (int i = 0; i + 11 <= size; ++i) {
                bool head = true;
                for (int k = 0; k < 7; ++k)
                    if (line[size_t(i + k)] != kPat[k]) { head = false; break; }
                if (head) {
                    bool tail = true;
                    for (int k = 7; k < 11; ++k)
                        if (line[size_t(i + k)]) { tail = false; break; }
                    if (tail) score += 40;
                }
                bool mid = true;
                for (int k = 0; k < 7; ++k)
                    if (line[size_t(i + 4 + k)] != kPat[k]) { mid = false; break; }
                if (mid) {
                    bool front = true;
                    for (int k = 0; k < 4; ++k)
                        if (line[size_t(i + k)]) { front = false; break; }
                    if (front) score += 40;
                }
            }
        }
    }

    // 规则 2：2x2 同色块
    for (int r = 0; r + 1 < size; ++r) {
        for (int c = 0; c + 1 < size; ++c) {
            const int v = g.at(r, c);
            if (v == g.at(r, c + 1) && v == g.at(r + 1, c) && v == g.at(r + 1, c + 1))
                score += 3;
        }
    }

    // 规则 4：黑白比例偏离 50%
    int dark = 0;
    for (int i = 0; i < size * size; ++i) dark += g.cell[size_t(i)];
    const int total = size * size;
    score += (std::abs(dark * 100 / total - 50) / 5) * 10;

    return score;
}

Grid buildGrid(const std::string &raw, int version) {
    const int size = version * 4 + 17;

    Grid base(size);
    drawFunction(base, version);

    const std::vector<int> cw = encodeData(raw, version);
    const std::vector<int> stream = interleave(cw, version);

    std::vector<int> bits;
    bits.reserve(stream.size() * 8);
    for (size_t i = 0; i < stream.size(); ++i)
        for (int k = 7; k >= 0; --k) bits.push_back((stream[i] >> k) & 1);

    placeData(base, bits);

    int bestScore = INT_MAX;
    Grid best;
    for (int mask = 0; mask < 8; ++mask) {
        Grid g = base;
        applyMask(g, mask);

        // 写格式信息（两份：左上 + 右上/左下）
        const int bits15 = formatBits(mask);
        for (int i = 0; i < 6; ++i) g.set(i, 8, uint8_t((bits15 >> i) & 1));
        g.set(7, 8, uint8_t((bits15 >> 6) & 1));
        g.set(8, 8, uint8_t((bits15 >> 7) & 1));
        g.set(8, 7, uint8_t((bits15 >> 8) & 1));
        for (int i = 9; i < 15; ++i) g.set(8, 14 - i, uint8_t((bits15 >> i) & 1));
        for (int i = 0; i < 8; ++i) g.set(8, size - 1 - i, uint8_t((bits15 >> i) & 1));
        for (int i = 8; i < 15; ++i)
            g.set(size - 15 + i, 8, uint8_t((bits15 >> i) & 1));
        g.set(size - 8, 8, 1);

        const int p = penalty(g);
        if (p < bestScore) {
            bestScore = p;
            best = std::move(g);
        }
    }
    return best;
}

} // namespace

// ============================================================================
//  对外接口
// ============================================================================

std::vector<uint8_t> QrCodeGen::encodeMatrix(const std::string &utf8Text, int *outSize)
{
    if (outSize) *outSize = 0;
    if (utf8Text.empty()) return {};

    const int version = pickVersion(int(utf8Text.size()));
    if (version <= 0) return {};            // 超出本实现支持的容量

    const Grid g = buildGrid(utf8Text, version);
    if (outSize) *outSize = g.size;
    return g.cell;
}

// ============================================================================
//  Qt 渲染
// ============================================================================

#ifndef QC_QRCODE_NO_QT

#include <QByteArray>
#include <QImage>
#include <QPixmap>
#include <QString>

namespace {

// 把 0/1 矩阵渲染成灰度图：一个模块一个实心方块
QImage renderMatrix(const std::vector<uint8_t> &mat, int size, int scale, int border)
{
    if (scale < 1) scale = 1;
    if (border < 0) border = 0;

    const int dim = (size + border * 2) * scale;
    QImage img(dim, dim, QImage::Format_Grayscale8);
    if (img.isNull()) return QImage();
    img.fill(255);                          // 白底

    // 直接用 memset 写行，比逐像素 setPixel 快得多
    for (int r = 0; r < size; ++r) {
        const int y0 = (r + border) * scale;
        for (int c = 0; c < size; ++c) {
            if (!mat[size_t(r) * size_t(size) + size_t(c)]) continue;
            const int x0 = (c + border) * scale;
            for (int y = 0; y < scale; ++y) {
                uchar *row = img.scanLine(y0 + y);
                std::memset(row + x0, 0, size_t(scale));    // 0 = 黑
            }
        }
    }
    return img;
}

} // namespace

QImage QrCodeGen::generate(const QString &text, int scale, int border)
{
    const QByteArray utf8 = text.toUtf8();
    int size = 0;
    const std::vector<uint8_t> mat = encodeMatrix(std::string(utf8.constData(),
                                                             size_t(utf8.size())), &size);
    if (mat.empty() || size <= 0) return QImage();
    return renderMatrix(mat, size, scale, border);
}

QPixmap QrCodeGen::toPixmap(const QString &text, int scale, int border)
{
    return QPixmap::fromImage(generate(text, scale, border));
}

QPixmap QrCodeGen::toPixmapFit(const QString &text, int maxPx, int border)
{
    if (border < 0) border = 0;
    const QByteArray utf8 = text.toUtf8();
    int size = 0;
    const std::vector<uint8_t> mat = encodeMatrix(std::string(utf8.constData(),
                                                             size_t(utf8.size())), &size);
    if (mat.empty() || size <= 0) return QPixmap();

    const int modules = size + border * 2;              // 含静区的总模块数
    int scale = (maxPx > 0) ? (maxPx / modules) : 8;
    if (scale < 1) scale = 1;
    return QPixmap::fromImage(renderMatrix(mat, size, scale, border));
}

#endif // QC_QRCODE_NO_QT
