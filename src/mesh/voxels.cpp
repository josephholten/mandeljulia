#include "mesh/voxels.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <utility>

namespace mj {
namespace {

using Word = std::uint64_t;

// Spread the set bits of `g` towards higher bits through runs of set bits of `p` (g within
// p): a Kogge-Stone occluded fill.
Word fill_up(Word g, Word p) {
    g |= p & (g << 1);
    p &= p << 1;
    g |= p & (g << 2);
    p &= p << 2;
    g |= p & (g << 4);
    p &= p << 4;
    g |= p & (g << 8);
    p &= p << 8;
    g |= p & (g << 16);
    p &= p << 16;
    g |= p & (g << 32);
    return g;
}

Word fill_down(Word g, Word p) {
    g |= p & (g >> 1);
    p &= p >> 1;
    g |= p & (g >> 2);
    p &= p >> 2;
    g |= p & (g >> 4);
    p &= p >> 4;
    g |= p & (g >> 8);
    p &= p >> 8;
    g |= p & (g >> 16);
    p &= p >> 16;
    g |= p & (g >> 32);
    return g;
}

// Grow `reached` along the runs of `mask` that it touches, across word boundaries: a pass
// up and a pass down cover a whole run from any of its bits.
void fill_row(Word* reached, const Word* mask, int words) {
    Word carry = 0;
    for (int w = 0; w < words; ++w) {
        const Word g = fill_up(reached[w] | (carry & mask[w] & 1), mask[w]);
        reached[w] = g;
        carry = g >> 63;
    }
    carry = 0;
    for (int w = words - 1; w >= 0; --w) {
        const Word g = fill_down(reached[w] | ((carry & (mask[w] >> 63)) << 63), mask[w]);
        reached[w] = g;
        carry = g & 1;
    }
}

// The row and its neighbours at x - 1 and x + 1. Bits beyond the row may come out set; the
// callers mask them.
void dilate_row(const Word* in, Word* out, int words) {
    for (int w = 0; w < words; ++w) {
        Word d = in[w] | (in[w] << 1) | (in[w] >> 1);
        if (w > 0) d |= in[w - 1] >> 63;
        if (w + 1 < words) d |= in[w + 1] << 63;
        out[w] = d;
    }
}

} // namespace

BitGrid::BitGrid(int nx, int ny, int nz)
    : nx_(nx), ny_(ny), nz_(nz), words_((nx + 63) / 64),
      tail_(nx % 64 == 0 ? ~Word{0} : (Word{1} << (nx % 64)) - 1),
      bits_(static_cast<std::size_t>(words_) * ny * nz, 0) {}

std::size_t BitGrid::count() const {
    return count(0, nz_);
}

std::size_t BitGrid::count(int z_begin, int z_end) const {
    const std::size_t plane = static_cast<std::size_t>(words_) * ny_;
    std::size_t n = 0;
    for (std::size_t i = static_cast<std::size_t>(z_begin) * plane;
         i < static_cast<std::size_t>(z_end) * plane; ++i)
        n += static_cast<std::size_t>(std::popcount(bits_[i]));
    return n;
}

void BitGrid::complement() {
    for (std::size_t i = 0; i < bits_.size(); ++i)
        bits_[i] = ~bits_[i] & word_mask(static_cast<int>(i % static_cast<std::size_t>(words_)));
}

FloodFill::FloodFill(const BitGrid& mask, bool complement, BitGrid& reached,
                     Connectivity connectivity)
    : mask_(mask), complement_(complement), reached_(reached), connectivity_(connectivity),
      queued_(mask.rows(), 0), row_mask_(static_cast<std::size_t>(mask.words_per_row())),
      dilated_(static_cast<std::size_t>(mask.words_per_row())) {}

void FloodFill::queue(std::size_t row) {
    if (queued_[row]) return;
    queued_[row] = 1;
    stack_.push_back(static_cast<std::uint32_t>(row));
}

void FloodFill::seed(int x, int y, int z) {
    const Word bit = Word{1} << (x & 63);
    if (!(mask_word(mask_.row(y, z), x >> 6) & bit)) return;
    Word& word = reached_.row(y, z)[x >> 6];
    if (word & bit) return;
    word |= bit;
    ++count_;
    queue(static_cast<std::size_t>(z) * mask_.ny() + y);
}

void FloodFill::seed_boundary() {
    const int nx = mask_.nx(), ny = mask_.ny(), nz = mask_.nz(), words = mask_.words_per_row();
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y) {
            if (y == 0 || y == ny - 1 || z == 0 || z == nz - 1) {
                const Word* m = mask_.row(y, z);
                Word* r = reached_.row(y, z);
                bool any = false;
                for (int w = 0; w < words; ++w) {
                    const Word add = mask_word(m, w) & ~r[w];
                    r[w] |= add;
                    count_ += static_cast<std::size_t>(std::popcount(add));
                    any |= add != 0;
                }
                if (any) queue(static_cast<std::size_t>(z) * ny + y);
            } else {
                seed(0, y, z);
                seed(nx - 1, y, z);
            }
        }
}

std::size_t FloodFill::run() {
    step(std::numeric_limits<std::size_t>::max());
    return take_count();
}

bool FloodFill::step(std::size_t rows) {
    for (; rows > 0 && !stack_.empty(); --rows) {
        const std::size_t row = stack_.back();
        stack_.pop_back();
        queued_[row] = 0;
        process(row);
        ++processed_;
    }
    return stack_.empty();
}

std::size_t FloodFill::take_count() {
    return std::exchange(count_, 0);
}

void FloodFill::process(std::size_t row) {
    const int ny = mask_.ny(), words = mask_.words_per_row();
    const int y = static_cast<int>(row % static_cast<std::size_t>(ny));
    const int z = static_cast<int>(row / static_cast<std::size_t>(ny));
    Word* r = reached_.row(y, z);
    const Word* m = mask_.row(y, z);
    for (int w = 0; w < words; ++w) row_mask_[w] = mask_word(m, w);

    std::size_t before = 0, after = 0;
    for (int w = 0; w < words; ++w) before += static_cast<std::size_t>(std::popcount(r[w]));
    fill_row(r, row_mask_.data(), words);
    for (int w = 0; w < words; ++w) after += static_cast<std::size_t>(std::popcount(r[w]));
    count_ += after - before;

    // Face neighbours (dy or dz = +-1) see x - 1, x, x + 1 under 18-connectivity; the four
    // edge neighbours in the y-z plane see only x.
    const Word* face_source = r;
    if (connectivity_ == Connectivity::edge18) {
        dilate_row(r, dilated_.data(), words);
        face_source = dilated_.data();
    }
    pass_on(face_source, y - 1, z);
    pass_on(face_source, y + 1, z);
    pass_on(face_source, y, z - 1);
    pass_on(face_source, y, z + 1);
    if (connectivity_ == Connectivity::edge18)
        for (const int dz : {-1, 1})
            for (const int dy : {-1, 1}) pass_on(r, y + dy, z + dz);
}

void FloodFill::pass_on(const Word* source, int y, int z) {
    if (y < 0 || z < 0 || y >= mask_.ny() || z >= mask_.nz()) return;
    const Word* m = mask_.row(y, z);
    Word* r = reached_.row(y, z);
    bool changed = false;
    for (int w = 0; w < mask_.words_per_row(); ++w) {
        const Word add = source[w] & mask_word(m, w) & ~r[w];
        if (!add) continue;
        r[w] |= add;
        count_ += static_cast<std::size_t>(std::popcount(add));
        changed = true;
    }
    if (changed) queue(static_cast<std::size_t>(z) * mask_.ny() + y);
}

namespace {

// Rows per step of a flood fill between looks at the budget: a few hundred microseconds.
constexpr std::size_t k_rows_per_step = 2048;

// Runs `fill` to the end, pausing between steps. `rows` (the grid's) scales the progress.
Task<std::size_t> run_fill(FloodFill& fill, std::size_t rows, Budget& budget) {
    const std::size_t start = fill.rows_processed();
    while (!fill.step(k_rows_per_step)) {
        // A row is usually processed once or twice; the bar slows down rather than stops.
        const double done =
            static_cast<double>(fill.rows_processed() - start) / static_cast<double>(rows);
        budget.progress(done / (done + 0.5) * 1.5);
        co_await budget;
    }
    co_return fill.take_count();
}

} // namespace

std::size_t fill_enclosed(BitGrid& solid) {
    Budget unlimited;
    return run(fill_enclosed(solid, unlimited), unlimited);
}

Task<std::size_t> fill_enclosed(BitGrid& solid, Budget& budget) {
    BitGrid outside(solid.nx(), solid.ny(), solid.nz());
    FloodFill fill(solid, true, outside, Connectivity::face6);
    fill.seed_boundary();
    co_await run_fill(fill, solid.rows(), budget);
    std::size_t filled = 0;
    const int words = solid.words_per_row();
    for (int z = 0; z < solid.nz(); ++z) {
        for (int y = 0; y < solid.ny(); ++y) {
            Word* s = solid.row(y, z);
            const Word* o = outside.row(y, z);
            for (int w = 0; w < words; ++w) {
                const Word cavity = ~s[w] & ~o[w] & solid.word_mask(w);
                filled += static_cast<std::size_t>(std::popcount(cavity));
                s[w] |= cavity;
            }
        }
        co_await budget;
    }
    co_return filled;
}

ComponentStats remove_small_components(BitGrid& solid, std::int64_t min_voxels) {
    Budget unlimited;
    return run(remove_small_components(solid, min_voxels, unlimited), unlimited);
}

Task<ComponentStats> remove_small_components(BitGrid& solid, std::int64_t min_voxels,
                                             Budget& budget) {
    struct Component {
        int x, y, z;
        std::size_t size;
    };
    std::vector<Component> components;
    {
        BitGrid visited(solid.nx(), solid.ny(), solid.nz());
        FloodFill fill(solid, false, visited, Connectivity::edge18);
        for (int z = 0; z < solid.nz(); ++z) {
            for (int y = 0; y < solid.ny(); ++y)
                for (int w = 0; w < solid.words_per_row(); ++w)
                    for (Word left = solid.row(y, z)[w] & ~visited.row(y, z)[w]; left;
                         left = solid.row(y, z)[w] & ~visited.row(y, z)[w]) {
                        const int x = 64 * w + std::countr_zero(left);
                        fill.seed(x, y, z);
                        while (!fill.step(k_rows_per_step)) co_await budget;
                        components.push_back({x, y, z, fill.take_count()});
                    }
            budget.progress(0.8 * (z + 1) / solid.nz());
            co_await budget;
        }
    }

    ComponentStats stats;
    stats.components = components.size();
    if (components.empty()) co_return stats;
    const auto largest = std::ranges::max_element(components, {}, &Component::size);
    stats.largest = largest->size;
    std::vector<Component> kept;
    for (const Component& c : components) {
        const bool keep =
            min_voxels < 0 ? &c == &*largest : c.size >= static_cast<std::size_t>(min_voxels);
        if (keep)
            kept.push_back(c);
        else
            stats.removed_voxels += c.size;
    }
    stats.kept = kept.size();
    if (kept.size() == components.size()) co_return stats;

    BitGrid result(solid.nx(), solid.ny(), solid.nz());
    FloodFill fill(solid, false, result, Connectivity::edge18);
    for (const Component& c : kept) fill.seed(c.x, c.y, c.z);
    while (!fill.step(k_rows_per_step)) co_await budget;
    solid = std::move(result);
    co_return stats;
}

Task<std::size_t> count_solid(const BitGrid& solid, Budget& budget) {
    std::size_t n = 0;
    for (int z = 0; z < solid.nz(); z += 16) {
        n += solid.count(z, std::min(z + 16, solid.nz()));
        co_await budget;
    }
    co_return n;
}

namespace {

// out = in dilated by one step (6- or 26-neighbourhood), clipped to the box. With
// `complement`, `in` is read complemented.
Task<bool> dilate(const BitGrid& in, bool complement, BitGrid& out, bool cube, Budget& budget) {
    const int ny = in.ny(), nz = in.nz(), words = in.words_per_row();
    std::vector<Word> a(static_cast<std::size_t>(words)), d(static_cast<std::size_t>(words));
    auto load = [&](int y, int z, Word* dst) {
        const Word* r = in.row(y, z);
        for (int w = 0; w < words; ++w) dst[w] = complement ? ~r[w] & in.word_mask(w) : r[w];
    };
    for (int z = 0; z < nz; ++z) {
        co_await budget;
        for (int y = 0; y < ny; ++y) {
            Word* o = out.row(y, z);
            std::fill(o, o + words, Word{0});
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy) {
                    const int yy = y + dy, zz = z + dz;
                    if (yy < 0 || zz < 0 || yy >= ny || zz >= nz) continue;
                    const int distance = (dy != 0) + (dz != 0);
                    if (!cube && distance > 1) continue;
                    load(yy, zz, a.data());
                    // The 6-neighbourhood shifts along x only in the centre row.
                    if (cube || distance == 0) {
                        dilate_row(a.data(), d.data(), words);
                        for (int w = 0; w < words; ++w) o[w] |= d[w];
                    } else {
                        for (int w = 0; w < words; ++w) o[w] |= a[w];
                    }
                }
            for (int w = 0; w < words; ++w) o[w] &= in.word_mask(w);
        }
    }
    co_return true;
}

} // namespace

std::size_t close_solid(BitGrid& solid, int radius) {
    Budget unlimited;
    return run(close_solid(solid, radius, unlimited), unlimited);
}

Task<std::size_t> close_solid(BitGrid& solid, int radius, Budget& budget) {
    if (radius <= 0) co_return 0;
    const std::size_t before = co_await count_solid(solid, budget);
    BitGrid a = solid, b(solid.nx(), solid.ny(), solid.nz());
    for (int i = 0; i < radius; ++i) {
        co_await dilate(a, false, b, i % 2 == 1, budget);
        std::swap(a, b);
        budget.progress(0.5 * (i + 1) / radius);
    }
    // Erosion is the complement of the dilated complement. The complement is clipped to the
    // box, so beyond the box acts as solid and the box faces are not eaten away.
    for (int i = radius - 1; i >= 0; --i) {
        co_await dilate(a, true, b, i % 2 == 1, budget);
        b.complement();
        std::swap(a, b);
        budget.progress(0.5 + 0.5 * (radius - i) / radius);
    }
    solid = std::move(a);
    co_return co_await count_solid(solid, budget) - before;
}

} // namespace mj
