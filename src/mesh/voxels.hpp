#pragma once

// Voxel grids at one bit per voxel, and the cleanup passes that make a thresholded fractal
// printable: filling enclosed cavities, dropping small components, morphological closing.
// A 1024^3 grid takes 128 MiB.
//
// Connectivity is chosen to match the surface that marching_cubes.hpp extracts, so that what
// the cleanup sees as connected is exactly what ends up as one closed surface:
//   - the solid is 18-connected: voxels sharing a face or an edge belong together;
//   - the outside is 6-connected: only voxels sharing a face.
// (18, 6) is a complementary pair (each class separates the other), and it is the one the
// marching cubes table implements: on a face with two diagonal solid corners the surface
// keeps the solid connected and separates the two outside corners. An outside region that
// touches the rest of the outside only along an edge is therefore enclosed, and is filled.

#include "mesh/resumable.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mj {

class BitGrid {
public:
    BitGrid() = default;
    BitGrid(int nx, int ny, int nz);

    int nx() const { return nx_; }
    int ny() const { return ny_; }
    int nz() const { return nz_; }
    // Rows run along x and are padded to whole 64-bit words; padding bits stay zero.
    int words_per_row() const { return words_; }
    std::uint64_t tail_mask() const { return tail_; } // valid bits of a row's last word
    std::uint64_t word_mask(int w) const { return w == words_ - 1 ? tail_ : ~std::uint64_t{0}; }
    std::size_t rows() const { return static_cast<std::size_t>(ny_) * nz_; }
    std::size_t voxels() const { return static_cast<std::size_t>(nx_) * ny_ * nz_; }

    std::uint64_t* row(int y, int z) {
        return bits_.data() + (static_cast<std::size_t>(z) * ny_ + y) * words_;
    }
    const std::uint64_t* row(int y, int z) const {
        return bits_.data() + (static_cast<std::size_t>(z) * ny_ + y) * words_;
    }
    bool get(int x, int y, int z) const { return (row(y, z)[x >> 6] >> (x & 63)) & 1; }
    void set(int x, int y, int z, bool value = true) {
        const std::uint64_t bit = std::uint64_t{1} << (x & 63);
        std::uint64_t& word = row(y, z)[x >> 6];
        word = value ? word | bit : word & ~bit;
    }

    std::size_t count() const;                       // voxels set
    std::size_t count(int z_begin, int z_end) const; // in planes z_begin .. z_end - 1
    void complement();                               // within the box; padding stays zero

    bool operator==(const BitGrid&) const = default;

private:
    int nx_ = 0, ny_ = 0, nz_ = 0, words_ = 0;
    std::uint64_t tail_ = 0;
    std::vector<std::uint64_t> bits_;
};

enum class Connectivity {
    face6,  // neighbours share a face
    edge18, // neighbours share a face or an edge
};

// Flood fill without recursion, a row of voxels at a time: within a row the fill spreads
// along runs with word-parallel bit operations, and rows whose reached set grew are queued
// to pass it on to their neighbouring rows. `reached` is filled within `mask` (or within its
// complement), and keeps what it already holds. The queue lives in the object, so a fill can
// stop after some rows and go on later (step).
class FloodFill {
public:
    FloodFill(const BitGrid& mask, bool complement, BitGrid& reached, Connectivity connectivity);

    void seed(int x, int y, int z); // if inside the mask and not yet reached
    void seed_boundary();           // every mask voxel on the six faces of the box
    std::size_t run();              // voxels reached since the last run, seeds included
    // Processes up to `rows` queued rows; true once the queue is empty. take_count() is then
    // what run() would have returned.
    bool step(std::size_t rows);
    std::size_t take_count();
    std::size_t rows_processed() const { return processed_; } // in total, for progress

private:
    std::uint64_t mask_word(const std::uint64_t* row, int w) const {
        return complement_ ? ~row[w] & mask_.word_mask(w) : row[w];
    }
    void queue(std::size_t row);
    void process(std::size_t row);
    void pass_on(const std::uint64_t* source, int y, int z);

    const BitGrid& mask_;
    bool complement_;
    BitGrid& reached_;
    Connectivity connectivity_;
    std::vector<std::uint8_t> queued_;
    std::vector<std::uint32_t> stack_;
    std::vector<std::uint64_t> row_mask_, dilated_;
    std::size_t count_ = 0, processed_ = 0;
};

// Each pass also comes as a stage (mesh/resumable.hpp) that pauses every few milliseconds of
// work; the plain functions run it straight through.

// Make every non-solid voxel solid that is not 6-connected to the box boundary (everything
// beyond the box counts as outside). Returns the number of voxels filled.
std::size_t fill_enclosed(BitGrid& solid);
Task<std::size_t> fill_enclosed(BitGrid& solid, Budget& budget);

struct ComponentStats {
    std::size_t components = 0; // 18-connected solid components before
    std::size_t kept = 0;
    std::size_t largest = 0; // voxels
    std::size_t removed_voxels = 0;
};

// Remove 18-connected solid components with fewer than `min_voxels` voxels. A negative
// `min_voxels` keeps only the largest component, 0 keeps everything.
ComponentStats remove_small_components(BitGrid& solid, std::int64_t min_voxels);
Task<ComponentStats> remove_small_components(BitGrid& solid, std::int64_t min_voxels,
                                             Budget& budget);

// Morphological closing by `radius` voxels: `radius` dilation steps, then as many erosion
// steps, alternating the 6- and the 26-neighbourhood so the structuring element approximates
// a ball. Gaps and channels narrower than about 2 * radius close up. Beyond the box counts as
// solid for the erosion, so cut faces stay where they are. Returns the voxels added.
std::size_t close_solid(BitGrid& solid, int radius);
Task<std::size_t> close_solid(BitGrid& solid, int radius, Budget& budget);

// count(), pausing between planes.
Task<std::size_t> count_solid(const BitGrid& solid, Budget& budget);

} // namespace mj
