#pragma once
#include <vector>
#include <string>
#include <memory>
#include <cmath>
#include <cstdint>

struct SampleBuffer {
	std::vector<float> left;  // mono or left channel
	std::vector<float> right; // right channel (same size as left when stereo)
	int sampleRate = 44100;
	std::string path;
	std::string name;
	bool stereo = false;

	bool loaded() const { return !left.empty(); }
	size_t frames() const { return left.size(); }

	float sampleL(double pos) const {
		if (left.empty()) return 0.f;
		size_t i0 = (size_t)std::floor(pos);
		if (i0 >= left.size()) i0 = left.size() - 1;
		size_t i1 = std::min(i0 + 1, left.size() - 1);
		float frac = (float)(pos - std::floor(pos));
		return left[i0] + (left[i1] - left[i0]) * frac;
	}
	float sampleR(double pos) const {
		const std::vector<float>& d = (stereo && right.size() == left.size()) ? right : left;
		if (d.empty()) return 0.f;
		size_t i0 = (size_t)std::floor(pos);
		if (i0 >= d.size()) i0 = d.size() - 1;
		size_t i1 = std::min(i0 + 1, d.size() - 1);
		float frac = (float)(pos - std::floor(pos));
		return d[i0] + (d[i1] - d[i0]) * frac;
	}

	static float cubicInterp(const std::vector<float>& d, double pos) {
		if (d.empty()) return 0.f;
		int i1 = (int)std::floor(pos);
		int i0 = i1 - 1;
		int i2 = i1 + 1;
		int i3 = i1 + 2;
		auto at = [&](int i) -> float {
			if (i < 0) i = 0;
			if (i >= (int)d.size()) i = (int)d.size() - 1;
			return d[(size_t)i];
		};
		float x = (float)(pos - std::floor(pos));
		float a = at(i0), b = at(i1), c = at(i2), dd = at(i3);
		float c0 = b;
		float c1 = 0.5f * (c - a);
		float c2 = a - 2.5f*b + 2.f*c - 0.5f*dd;
		float c3 = 0.5f*(dd - a) + 1.5f*(b - c);
		return ((c3*x + c2)*x + c1)*x + c0;
	}
	float sampleLHQ(double pos) const { return cubicInterp(left, pos); }
	float sampleRHQ(double pos) const {
		const std::vector<float>& d = (stereo && right.size() == left.size()) ? right : left;
		return cubicInterp(d, pos);
	}

	static std::shared_ptr<SampleBuffer> load(const std::string& path);
};
