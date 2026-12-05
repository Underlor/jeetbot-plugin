#include "core/correlate.hpp"

#include "core/marker.hpp"

#include <algorithm>
#include <cmath>

namespace jbm {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kTaps = 129;             // decimating low-pass, odd so that it delays by a whole number of samples
constexpr double kCutoff = 0.375;      // of the decimated rate: 4.5 kHz at 12 kHz, above the marker's band
constexpr double kMadToSigma = 1.4826; // median absolute deviation to standard deviation of a normal distribution

// In-place radix-2 FFT on separate real and imaginary parts; n is a power of two. The inverse is not scaled.
void fft(std::vector<double> &re, std::vector<double> &im, bool inverse)
{
	const size_t n = re.size();
	for (size_t i = 1, j = 0; i < n; i++) {
		size_t bit = n >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			std::swap(re[i], re[j]);
			std::swap(im[i], im[j]);
		}
	}
	std::vector<double> wr(n / 2), wi(n / 2);
	for (size_t k = 0; k < n / 2; k++) {
		wr[k] = std::cos(2.0 * kPi * double(k) / double(n));
		wi[k] = (inverse ? 1.0 : -1.0) * std::sin(2.0 * kPi * double(k) / double(n));
	}
	double *pr = re.data(), *pi = im.data();
	for (size_t len = 2; len <= n; len <<= 1) {
		const size_t half = len / 2, step = n / len;
		for (size_t i = 0; i < n; i += len) {
			for (size_t k = 0; k < half; k++) {
				const double cr = wr[k * step], ci = wi[k * step];
				const size_t u = i + k, v = u + half;
				const double vr = pr[v] * cr - pi[v] * ci, vi = pr[v] * ci + pi[v] * cr;
				pr[v] = pr[u] - vr;
				pi[v] = pi[u] - vi;
				pr[u] += vr;
				pi[u] += vi;
			}
		}
	}
}

// Windowed-sinc low-pass (Blackman) for decimation by d.
std::vector<double> lowpass(int d)
{
	std::vector<double> h(kTaps);
	const double fc = kCutoff / d; // of the input rate, cycles per sample
	const int mid = kTaps / 2;
	double sum = 0;
	for (int i = 0; i < kTaps; i++) {
		const int m = i - mid;
		const double sinc = m == 0 ? 2.0 * fc : std::sin(2.0 * kPi * fc * m) / (kPi * m);
		const double w = 0.42 - 0.5 * std::cos(2.0 * kPi * i / (kTaps - 1)) +
				 0.08 * std::cos(4.0 * kPi * i / (kTaps - 1));
		h[i] = sinc * w;
		sum += h[i];
	}
	for (double &v : h)
		v /= sum;
	return h;
}

std::vector<double> decimate(const std::vector<float> &x, int d, const std::vector<double> &h)
{
	if (d == 1)
		return std::vector<double>(x.begin(), x.end());
	const long n = long(x.size()), taps = long(h.size()), mid = taps / 2;
	const float *px = x.data();
	const double *ph = h.data();
	std::vector<double> out(size_t((n + d - 1) / d));
	for (size_t j = 0; j < out.size(); j++) {
		const long c = long(j) * d - mid; // input index under the first tap
		const long t_end = std::min(taps, n - c);
		double acc = 0;
		for (long t = std::max(0L, -c); t < t_end; t++)
			acc += ph[t] * px[c + t];
		out[j] = acc;
	}
	return out;
}

double rms_db(const std::vector<float> &x)
{
	double e = 0;
	for (float v : x)
		e += double(v) * v;
	return x.empty() || e <= 0 ? -INFINITY : 10.0 * std::log10(e / double(x.size()));
}

double to_db(double amplitude)
{
	return amplitude > 0 ? 20.0 * std::log10(amplitude) : -INFINITY;
}
} // namespace

InputResult analyse(const std::vector<float> &marker, const std::vector<float> &input, int rate)
{
	InputResult r;
	if (input.empty() || rate <= 0 || rms_db(input) < kSilentDb)
		return r; // Silent
	r.cls = InputClass::Noisy;
	if (marker.empty())
		return r;

	const int d = std::max(1, (rate + kAnalysisMaxRate - 1) / kAnalysisMaxRate);
	const double rate_d = double(rate) / d;
	const std::vector<double> h = lowpass(d);
	const std::vector<double> m = decimate(marker, d, h);
	std::vector<double> x = decimate(input, d, h);

	// Matched filter: c[l] = sum_n x[n + l] m[n] for lags 0..lmax, analytic, so that its magnitude does not depend
	// on where between two samples the route's delay falls or on the phase a route adds.
	const size_t lmax = size_t(std::lround(kMaxLagSeconds * rate_d));
	x.resize(std::min(x.size(), lmax + m.size()));
	size_t n = 1;
	while (n < lmax + 1 + m.size())
		n <<= 1;
	std::vector<double> xr(n), xi(n), mr(n), mi(n);
	std::copy(x.begin(), x.end(), xr.begin());
	std::copy(m.begin(), m.end(), mr.begin());
	fft(xr, xi, false);
	fft(mr, mi, false);
	for (size_t k = 0; k < n; k++) {
		const double side = (k == 0 || k == n / 2 ? 1.0 : k < n / 2 ? 2.0 : 0.0) / double(n);
		// X * conj(M)
		const double re = xr[k] * mr[k] + xi[k] * mi[k], im = xi[k] * mr[k] - xr[k] * mi[k];
		xr[k] = re * side;
		xi[k] = im * side;
	}
	fft(xr, xi, true);
	auto mag = [&](size_t l) {
		return std::hypot(xr[l], xi[l]);
	};

	double energy = 0;
	for (double v : m)
		energy += v * v;
	size_t peak = 0;
	for (size_t l = 1; l <= lmax; l++)
		if (mag(l) > mag(peak))
			peak = l;

	// Floor: robust deviation of the correlation away from the peak.
	const size_t exclude = size_t(std::lround(kPeakExcludeSeconds * rate_d));
	std::vector<double> away;
	away.reserve(lmax + 1);
	for (size_t l = 0; l <= lmax; l++)
		if (l + exclude < peak || l > peak + exclude)
			away.push_back(std::fabs(xr[l]));
	double floor = 0;
	if (!away.empty()) {
		auto mid = away.begin() + long(away.size() / 2);
		std::nth_element(away.begin(), mid, away.end());
		floor = kMadToSigma * *mid;
	}

	const double peak_abs = mag(peak);
	r.lag_ms = float(double(peak) / rate_d * 1000.0);
	r.gain_db = float(to_db(energy > 0 ? peak_abs / energy : 0));
	if (floor > 0) {
		r.ratio_db = float(to_db(peak_abs / floor));
		r.min_detectable_db = float(to_db(std::pow(10.0, kHearsRatioDb / 20.0) * floor / energy));
	} else {
		r.ratio_db = peak_abs > 0 ? INFINITY : 0;
	}

	if (r.ratio_db >= kHearsRatioDb && r.gain_db >= kLeakGainDb)
		r.cls = InputClass::Hears;
	else if (r.min_detectable_db <= kLeakGainDb)
		r.cls = InputClass::Clean;
	return r;
}

} // namespace jbm
