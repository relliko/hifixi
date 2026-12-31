#include "ground.hpp"

#include "../bake/bake.hpp"
#include "../bake/collision.hpp"
#include "../bake/dat.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <thread>
#include <vector>
#include <windows.h>

namespace hifi::motion
{
	namespace
	{
		constexpr float kCell = 4.0f;
		constexpr uint32_t kMostCells = 1u << 20, kMostZone = 999; // (1000 and up: a Mog House's, which has no file)
		constexpr double kFlat = 0.70710678;                      // (a floor's normal's y at least: 45 degrees)

		struct cancelled
		{
		};

		struct floors
		{
			uint32_t zone = 0, wide = 0, deep = 0;
			float x0 = 0, z0 = 0, cell = kCell;
			std::vector<float> corners;             // x, y, z
			std::vector<uint32_t> triangles;        // three corners each
			std::vector<uint32_t> first, in;        // the triangles over each cell: in[first[c]] to in[first[c + 1]]
			double ms = 0;
			size_t bytes() const
			{
				return corners.capacity() * 4 + triangles.capacity() * 4 + first.capacity() * 4 + in.capacity() * 4;
			}
		};

		// The zone file's collision chunk alone (the whole file is up to four times as much)
		template <typename F>
		bool read_collision(uint32_t zone, std::vector<uint8_t> &out, std::string &why, F &&given_up)
		{
			const std::wstring path = bake::zone_dat_path(zone, why);
			if (path.empty())
				return false;
			FILE *f = nullptr;
			if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || f == nullptr)
			{
				why = "its file can't be read";
				return false;
			}
			bool ok = false;
			uint8_t head[16];
			why = "it has no collision";
			while (!given_up() && std::fread(head, 1, 16, f) == 16)
			{
				uint32_t w;
				std::memcpy(&w, head + 4, 4);
				const size_t size = size_t((w >> 7) & 0x7FFFF) * 16;
				if (size < 16)
					break;
				if ((w & 0x7F) == 0x1C)
				{
					out.resize(size - 16);
					constexpr size_t kPiece = 256 * 1024; // (given up between two of them: a slow disk's whole chunk is long)
					size_t got = 0;
					while (got < out.size() && !given_up())
					{
						const size_t n = std::fread(out.data() + got, 1, std::min(kPiece, out.size() - got), f);
						if (n == 0)
							break;
						got += n;
					}
					ok = got == out.size();
					why = ok ? "" : "its file is cut short";
					break;
				}
				if (std::fseek(f, long(size - 16), SEEK_CUR) != 0)
					break;
			}
			std::fclose(f);
			return ok;
		}

		// Corners given numbers, the same one the same number (nearly always: a corner whose place in the table another
		// took since is kept twice)
		struct numbers
		{
			struct entry
			{
				float p[3];
				uint32_t at;
			};
			std::vector<entry> table = std::vector<entry>(1u << 14, entry { {}, UINT32_MAX });
			uint32_t count = 0;
			template <typename F>
			uint32_t of(const double *q, F &&made)
			{
				const float p[3] = { float(q[0]), float(q[1]), float(q[2]) };
				uint32_t k[3];
				std::memcpy(k, p, 12);
				const uint32_t h = (k[0] * 0x9E3779B1u ^ k[1] * 0x85EBCA77u ^ k[2] * 0xC2B2AE3Du);
				entry &e = table[(h ^ h >> 15) & (table.size() - 1)];
				if (e.at == UINT32_MAX || std::memcmp(e.p, p, 12) != 0)
				{
					std::memcpy(e.p, p, 12);
					e.at = count++;
					made(p);
				}
				return e.at;
			}
		};

		bool is_floor(const bake::collision::triangle &t)
		{
			if (t.terrain == bake::collision::kShallow || t.terrain == bake::collision::kDeep)
				return false;
			double a[3], b[3];
			for (int k = 0; k < 3; ++k)
				a[k] = t.p[1][k] - t.p[0][k], b[k] = t.p[2][k] - t.p[0][k];
			const double x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
			// (facing up: the triangles of a mesh go round the other way than their normals; checked on six zones, where
			// the winding always agrees with the normals the file has)
			const double up = t.mirrored ? -y : y;
			return up > 1e-7 && up > kFlat * std::sqrt(x * x + y * y + z * z);
		}

		// The same triangle put there by several meshes kept once (a fifth of a desert's are); how many are left
		uint32_t once(std::vector<uint32_t> &t)
		{
			const uint32_t count = uint32_t(t.size() / 3);
			uint32_t size = 1024, left = 0;
			while (size < count + count / 2)
				size *= 2;
			std::vector<uint32_t> table(size, UINT32_MAX);
			const auto key = [&](uint32_t i, uint32_t k[3]) {
				std::memcpy(k, &t[size_t(i) * 3], 12);
				std::sort(k, k + 3);
			};
			for (uint32_t i = 0; i < count; ++i)
			{
				uint32_t k[3], o[3];
				key(i, k);
				uint32_t h = k[0] * 0x9E3779B1u ^ k[1] * 0x85EBCA77u ^ k[2] * 0xC2B2AE3Du;
				h = (h ^ h >> 15) & (size - 1);
				for (; table[h] != UINT32_MAX; h = (h + 1) & (size - 1))
				{
					key(table[h], o);
					if (std::memcmp(k, o, 12) == 0)
						break;
				}
				if (table[h] != UINT32_MAX)
					continue;
				table[h] = left;
				std::memmove(&t[size_t(left) * 3], &t[size_t(i) * 3], 12);
				left++;
			}
			std::vector<uint32_t>().swap(table);
			t.resize(size_t(left) * 3);
			t.shrink_to_fit();
			return left;
		}

		std::unique_ptr<floors> build(uint32_t zone, const std::atomic<uint32_t> &asking, uint32_t mine, std::string &why)
		{
			const auto from = std::chrono::steady_clock::now();
			bake::collision::reader rd;
			bake::result r;
			const auto given_up = [&] { return asking.load(std::memory_order_relaxed) != mine; };
			const bool there = read_collision(zone, rd.m, why, given_up);
			if (given_up())
				throw cancelled();
			if (!there)
				return nullptr;
			if (!bake::collision::open_mzb(rd, r))
			{
				why = r.why;
				return nullptr;
			}
			const auto each = [&](auto &&f) {
				uint32_t n = 0;
				bake::collision::each(rd, [&](const bake::collision::triangle &t) {
					if ((++n & 1023) == 0 && asking.load(std::memory_order_relaxed) != mine)
						throw cancelled();
					if (is_floor(t))
						f(t);
				});
			};
			// how many, and where (so nothing grows as it's filled)
			double lo[2] = { 1e30, 1e30 }, hi[2] = { -1e30, -1e30 };
			uint32_t count = 0, corners;
			{
				numbers n;
				each([&](const bake::collision::triangle &t) {
					count++;
					for (const auto &p : t.p)
					{
						n.of(p, [](const float *) {});
						lo[0] = std::min(lo[0], p[0]), hi[0] = std::max(hi[0], p[0]);
						lo[1] = std::min(lo[1], p[2]), hi[1] = std::max(hi[1], p[2]);
					}
				});
				corners = n.count;
			}
			if (count == 0 || !std::isfinite(lo[0] + lo[1] + hi[0] + hi[1]))
			{
				why = "it has no floor";
				return nullptr;
			}
			auto out = std::make_unique<floors>();
			out->zone = zone;
			out->corners.reserve(size_t(corners) * 3);
			out->triangles.reserve(size_t(count) * 3);
			{
				numbers n;
				each([&](const bake::collision::triangle &t) {
					for (const auto &p : t.p)
						out->triangles.push_back(n.of(p, [&](const float *q) { out->corners.insert(out->corners.end(), q, q + 3); }));
				});
			}
			rd = bake::collision::reader();
			count = once(out->triangles);
			if (asking.load() != mine)
				throw cancelled();
			out->x0 = float(lo[0]) - 0.01f, out->z0 = float(lo[1]) - 0.01f;
			for (;; out->cell *= 2)
			{
				const double w = (hi[0] - out->x0) / out->cell + 1, d = (hi[1] - out->z0) / out->cell + 1;
				if (w * d < kMostCells)
				{
					out->wide = uint32_t(w), out->deep = uint32_t(d);
					break;
				}
			}
			// the triangles of each cell, counted, then put in their places
			const auto over = [&](uint32_t t, auto &&f) {
				float a[2] = { 1e30f, 1e30f }, b[2] = { -1e30f, -1e30f };
				const float *q[3];
				for (int k = 0; k < 3; ++k)
				{
					const float *p = q[k] = &out->corners[size_t(out->triangles[size_t(t) * 3 + k]) * 3];
					a[0] = std::min(a[0], p[0]), b[0] = std::max(b[0], p[0]);
					a[1] = std::min(a[1], p[2]), b[1] = std::max(b[1], p[2]);
				}
				const auto place = [&](float v, float from_, uint32_t most) { return std::min(most - 1, uint32_t(std::max(0.0f, (v - from_) / out->cell))); };
				for (uint32_t z = place(a[1], out->z0, out->deep); z <= place(b[1], out->z0, out->deep); ++z)
					for (uint32_t x = place(a[0], out->x0, out->wide); x <= place(b[0], out->x0, out->wide); ++x)
					{
						// (all of the cell outside one of its sides: not over it)
						const float mx = out->x0 + (float(x) + 0.5f) * out->cell, mz = out->z0 + (float(z) + 0.5f) * out->cell, half = out->cell * 0.5f + 0.01f;
						const float turn = (q[1][0] - q[0][0]) * (q[2][2] - q[0][2]) - (q[1][2] - q[0][2]) * (q[2][0] - q[0][0]) < 0 ? -1.0f : 1.0f;
						bool out_of = false;
						for (int k = 0; k < 3 && !out_of; ++k)
						{
							const float *p = q[k], *n = q[(k + 1) % 3];
							const float ex = (n[0] - p[0]) * turn, ez = (n[2] - p[2]) * turn;
							out_of = ex * (mz - p[2]) - ez * (mx - p[0]) + (std::fabs(ex) + std::fabs(ez)) * half < 0;
						}
						if (!out_of)
							f(z * out->wide + x);
					}
			};
			const uint32_t cells = out->wide * out->deep;
			out->first.assign(size_t(cells) + 1, 0);
			for (uint32_t t = 0; t < count; ++t)
				over(t, [&](uint32_t c) { out->first[c]++; });
			uint32_t sum = 0;
			for (uint32_t &n : out->first)
				n = sum += n; // (each cell's end for now: the filling counts it down to its start)
			out->in.resize(sum);
			for (uint32_t t = 0; t < count; ++t)
				over(t, [&](uint32_t c) { out->in[--out->first[c]] = t; });
			out->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
			return out;
		}
	}

	struct ground::impl
	{
		// the game's thread's
		uint32_t asked = 0;
		std::unique_ptr<floors> live;
		std::string note;
		std::thread thread;
		// both's
		std::atomic<uint32_t> asking { 0 }; // (the number of the last asking: the same zone twice is two)
		std::atomic<bool> answered { false };
		std::mutex lock; // (below: held for a few instructions only)
		std::condition_variable wake;
		bool quit = false;
		uint32_t wanted = 0, answer_to = 0;
		std::unique_ptr<floors> answer;
		std::string answer_note;

		void run()
		{
			uint32_t did = 0;
			for (;;)
			{
				uint32_t zone, mine;
				{
					std::unique_lock<std::mutex> hold(lock);
					wake.wait(hold, [&] { return quit || asking.load() != did; });
					if (quit)
						return;
					mine = did = asking.load();
					zone = wanted;
				}
				if (zone == 0)
					continue;
				std::unique_ptr<floors> made;
				std::string why;
				try
				{
					made = build(zone, asking, mine, why);
				}
				catch (const cancelled &)
				{
					continue;
				}
				catch (const std::exception &e)
				{
					made.reset();
					why = e.what(); // (no memory left: no ground, and the feet stay the game's)
				}
				std::lock_guard<std::mutex> hold(lock);
				answer = std::move(made);
				answer_note = std::move(why);
				answer_to = mine;
				answered.store(true);
			}
		}
	};

	ground::ground() : impl_(std::make_unique<impl>()) {}
	ground::~ground() { stop(); }

	void ground::want(uint32_t zone)
	{
		impl &g = *impl_;
		if (zone > kMostZone)
			zone = 0;
		if (zone != g.asked)
		{
			g.asked = zone;
			g.live.reset();
			g.note.clear();
			if (zone == 0 && !g.thread.joinable())
				return;
			{
				std::lock_guard<std::mutex> hold(g.lock);
				g.wanted = zone;
				g.asking.fetch_add(1);
				g.answer.reset();
				g.answered.store(false);
			}
			if (!g.thread.joinable())
			{
				try
				{
					g.thread = std::thread([&g] { g.run(); });
					SetThreadPriority(g.thread.native_handle(), THREAD_PRIORITY_BELOW_NORMAL);
				}
				catch (const std::exception &)
				{
					g.note = "no thread to read it on";
				}
			}
			g.wake.notify_one();
			return;
		}
		if (g.answered.load())
		{
			std::lock_guard<std::mutex> hold(g.lock);
			g.answered.store(false);
			if (g.answer_to == g.asking.load())
				g.live = std::move(g.answer), g.note = g.answer_note;
			g.answer.reset();
		}
	}

	uint32_t ground::zone() const { return impl_->live ? impl_->live->zone : 0; }
	size_t ground::bytes() const { return impl_->live ? impl_->live->bytes() : 0; }

	std::string ground::status() const
	{
		const impl &g = *impl_;
		char t[160];
		if (g.live)
			std::snprintf(t, sizeof(t), "zone %u: %u floor triangles, %.1f MB, read in %.0f ms", g.live->zone, unsigned(g.live->triangles.size() / 3), double(g.live->bytes()) / 1e6, g.live->ms);
		else if (g.asked == 0)
			return "no zone";
		else
			std::snprintf(t, sizeof(t), "zone %u: %s", g.asked, g.note.empty() ? "being read" : g.note.c_str());
		return t;
	}

	void ground::stop()
	{
		impl &g = *impl_;
		if (g.thread.joinable())
		{
			// (below normal, it waits for a core while the CPU is busy, the caller the game's thread: seconds and more. Raised
			// for its last steps, as memwatch's and the pack streamer's; before the lock, which it may be holding)
			SetThreadPriority(g.thread.native_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
			{
				std::lock_guard<std::mutex> hold(g.lock);
				g.quit = true;
				g.asking.fetch_add(1); // (what's being read is given up)
			}
			g.wake.notify_one();
			g.thread.join();
		}
		impl_ = std::make_unique<impl>();
	}

	bool ground::at(const float p[3], float &y, float normal[3]) const
	{
		const floors *f = impl_->live.get();
		if (f == nullptr)
			return false;
		const float cx = (p[0] - f->x0) / f->cell, cz = (p[2] - f->z0) / f->cell;
		if (!(cx >= 0 && cz >= 0 && cx < float(f->wide) && cz < float(f->deep)))
			return false;
		const uint32_t cell = uint32_t(cz) * f->wide + uint32_t(cx);
		float best = 1e9f;
		uint32_t which = UINT32_MAX;
		for (uint32_t i = f->first[cell]; i < f->first[cell + 1]; ++i)
		{
			const uint32_t *c = &f->triangles[size_t(f->in[i]) * 3];
			const float *a = &f->corners[size_t(c[0]) * 3], *b = &f->corners[size_t(c[1]) * 3], *d = &f->corners[size_t(c[2]) * 3];
			const float ax = a[0] - d[0], az = a[2] - d[2], bx = b[0] - d[0], bz = b[2] - d[2], x = p[0] - d[0], z = p[2] - d[2];
			const float e = ax * bz - bx * az;
			if (e == 0.0f)
				continue;
			const float u = (x * bz - bx * z) / e, v = (ax * z - x * az) / e;
			constexpr float kSeam = -1e-3f; // (a point on the seam of two triangles is on one of them)
			if (!(u >= kSeam && v >= kSeam && u + v <= 1.0f - kSeam))
				continue;
			const float off = d[1] + u * (a[1] - d[1]) + v * (b[1] - d[1]) - p[1]; // (down: below the point)
			if (off >= -kAbove && off <= kBelow && std::fabs(off) < std::fabs(best))
				best = off, which = f->in[i];
		}
		if (which == UINT32_MAX)
			return false;
		const uint32_t *c = &f->triangles[size_t(which) * 3];
		const float *a = &f->corners[size_t(c[0]) * 3], *b = &f->corners[size_t(c[1]) * 3], *d = &f->corners[size_t(c[2]) * 3];
		const float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v[3] = { d[0] - a[0], d[1] - a[1], d[2] - a[2] };
		const float n[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
		const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) * (n[1] > 0 ? -1.0f : 1.0f);
		if (l == 0.0f)
			return false;
		normal[0] = n[0] / l, normal[1] = n[1] / l, normal[2] = n[2] / l;
		y = p[1] + best;
		return true;
	}
}
