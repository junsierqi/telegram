// Original QR drawing/math adapted from Telegram Desktop bf4f714036f21c750d535dab199c811b3f9bfdd4
// and Desktop App Toolkit lib_ui caaa3f1eb20bab7ef838c6aea35db2397e8f3f07.
// Copyright their Telegram Desktop/Desktop App Toolkit authors; GPL-3.0-or-later.
// Primary source: Telegram/SourceFiles/ui/effects/peer_qr_surface.cpp,
// ui/color_contrast.cpp, lib_ui/ui/image/image_prepare.cpp and animation_value.h.
// Explicit adapters: primitive/Qt types, generated style constants, resource path,
// source lib_qr API; field media provided through explicit width/ready/paint adapters.
#include "app_desktop/desktop_peer_qr.h"
#include "app_desktop/desktop_assets.h"
#include <QtWidgets>
#include <QtMath>
#include <QSvgRenderer>
#include <algorithm>
#include <ranges>
#include <map>
#include <array>
#include <limits>
#include <memory>
#include <functional>
#include <cmath>
#include <cstring>
#include <chrono>

namespace telegram_like::client::app_desktop {
namespace native_peer_qr_source {

namespace Qr {
struct Data {int size=0;std::vector<bool> values;QString payload;};
Data Encode(const QString& value){auto matrix=::desktop_assets::native_peer_qr_matrix(value);return {matrix.size,std::move(matrix.values),value};}
int ReplaceSize(const Data& data,int pixel){const auto elements=data.size/4;return (elements-(data.size-elements)%2)*pixel;}
}
using float64=double;using uint32=quint32;using uint64=quint64;using int32=qint32;
template<class T>using not_null=T;
namespace ranges=std::ranges;
#define TG_FORCE_INLINE inline
#define Expects(x) do {if(!(x))std::abort();}while(false)
#define Assert(x) Expects(x)
#define Ensures(x) Expects(x)
namespace base {int SafeRound(double x){return qRound(x);}}
namespace crl {using time=qint64;}
namespace st {constexpr int peerQrWaveOvershoot=71,peerQrWaveGlowFrom=107,peerQrWaveGlowTill=67,boxRadius=8;} // boxes.style/layers.style, explicit generated-style adapter
QString operator""_q(const char16_t* value,size_t size){return QString::fromUtf16(value,qsizetype(size));}
namespace anim {using transition=std::function<double(const double&,const double&)>;inline double interpolateToF(double a,double b,double k){return a+(b-a)*k;}
TG_FORCE_INLINE int interpolate(int a, int b, float64 b_ratio) {
	return base::SafeRound(interpolateToF(a, b, b_ratio));
}


using ShiftedMultiplier = uint64;

struct Shifted {
	Shifted() = default;
	Shifted(uint32 value) : value(value) {
	}
	Shifted(uint64 value) : value(value) {
	}
	uint64 value = 0;
};

TG_FORCE_INLINE Shifted operator+(Shifted a, Shifted b) {
	return Shifted(a.value + b.value);
}

TG_FORCE_INLINE Shifted operator*(Shifted shifted, ShiftedMultiplier multiplier) {
	return Shifted(shifted.value * multiplier);
}

TG_FORCE_INLINE Shifted operator*(ShiftedMultiplier multiplier, Shifted shifted) {
	return Shifted(shifted.value * multiplier);
}

TG_FORCE_INLINE Shifted shifted(uint32 components) {
	auto wide = static_cast<uint64>(components);
	return (wide & 0x00000000000000FFULL)
		| ((wide & 0x000000000000FF00ULL) << 8)
		| ((wide & 0x0000000000FF0000ULL) << 16)
		| ((wide & 0x00000000FF000000ULL) << 24);
}

TG_FORCE_INLINE uint32 unshifted(Shifted components) {
	return static_cast<uint32>((components.value & 0x000000000000FF00ULL) >> 8)
		| static_cast<uint32>((components.value & 0x00000000FF000000ULL) >> 16)
		| static_cast<uint32>((components.value & 0x0000FF0000000000ULL) >> 24)
		| static_cast<uint32>((components.value & 0xFF00000000000000ULL) >> 32);
}

TG_FORCE_INLINE Shifted reshifted(Shifted components) {
	return (components.value >> 8) & 0x00FF00FF00FF00FFULL;
}

TG_FORCE_INLINE Shifted shifted(QColor color) {
	// Make it premultiplied.
	auto alpha = static_cast<uint64>((color.alpha() & 0xFF) + 1);
	auto components = static_cast<uint64>(color.blue() & 0xFF)
		| (static_cast<uint64>(color.green() & 0xFF) << 16)
		| (static_cast<uint64>(color.red() & 0xFF) << 32)
		| (static_cast<uint64>(255) << 48);
	return reshifted(components * alpha);
}

TG_FORCE_INLINE uint32 getPremultiplied(QColor color) {
	// Make it premultiplied.
	auto alpha = static_cast<uint64>((color.alpha() & 0xFF) + 1);
	auto components = static_cast<uint64>(color.blue() & 0xFF)
		| (static_cast<uint64>(color.green() & 0xFF) << 16)
		| (static_cast<uint64>(color.red() & 0xFF) << 32)
		| (static_cast<uint64>(255) << 48);
	return unshifted(components * alpha);
}

TG_FORCE_INLINE uint32 getAlpha(Shifted components) {
	return (components.value & 0x00FF000000000000ULL) >> 48;
}

TG_FORCE_INLINE Shifted non_premultiplied(QColor color) {
	return static_cast<uint64>(color.blue() & 0xFF)
		| (static_cast<uint64>(color.green() & 0xFF) << 16)
		| (static_cast<uint64>(color.red() & 0xFF) << 32)
		| (static_cast<uint64>(color.alpha() & 0xFF) << 48);
}

TG_FORCE_INLINE QColor color(QColor a, QColor b, float64 b_ratio) {
	auto bOpacity = std::clamp(interpolate(0, 255, b_ratio), 0, 255) + 1;
	auto aOpacity = (256 - bOpacity);
	auto components = (non_premultiplied(a) * aOpacity + non_premultiplied(b) * bOpacity);
	return {
		static_cast<int>((components.value >> 40) & 0xFF),
		static_cast<int>((components.value >> 24) & 0xFF),
		static_cast<int>((components.value >>  8) & 0xFF),
		static_cast<int>((components.value >> 56) & 0xFF),
	};
}

TG_FORCE_INLINE QColor with_alpha(QColor color, float64 alpha) {
	color.setAlphaF(color.alphaF() * alpha);
	return color;
}
transition sineInOut = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto result = -(delta / 2) * (cos(M_PI * dt) - 1);

	Ensures(!std::isnan(result));
	return result;
};
transition easeOutCubic = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto t = dt - 1;
	Assert(!std::isnan(t));
	const auto result = delta * (t * t * t + 1);

	Ensures(!std::isnan(result));
	return result;
};
}
class PainterHighQualityEnabler {
public:
	PainterHighQualityEnabler(QPainter &p) : _painter(p) {
		static constexpr QPainter::RenderHint Hints[] = {
			QPainter::Antialiasing,
			QPainter::SmoothPixmapTransform,
			QPainter::TextAntialiasing
		};

		const auto hints = _painter.renderHints();
		for (const auto hint : Hints) {
			if (!(hints & hint)) {
				_hints |= hint;
			}
		}
		if (_hints) {
			_painter.setRenderHints(_hints);
		}
	}

	PainterHighQualityEnabler(
		const PainterHighQualityEnabler &other) = delete;
	PainterHighQualityEnabler &operator=(
		const PainterHighQualityEnabler &other) = delete;

	~PainterHighQualityEnabler() {
		if (_hints && _painter.isActive()) {
			_painter.setRenderHints(_hints, false);
		}
	}

private:
	QPainter &_painter;
	QPainter::RenderHints _hints;

};
namespace Images::StackBlur {constexpr auto kLanes=4;}
// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//




// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//

namespace Images::StackBlur {

// Plain fallback for targets with neither NEON nor SSE2 available.
struct Quad {
	uint32 lane[4];
};
using Divider = uint32;

[[nodiscard]] TG_FORCE_INLINE Divider MakeDivider(int radius) {
	const auto step = radius + 1;
	return uint32((0x80000000ULL + step - 1) / step);
}

// Halving twice by radius + 1 is floor(value / divsum), exact up to radius 213.
[[nodiscard]] TG_FORCE_INLINE Quad Divide(Quad value, Divider divider) {
	for (auto i = 0; i != 4; ++i) {
		const auto once = uint32((uint64(value.lane[i]) * divider) >> 31);
		value.lane[i] = uint32((uint64(once) * divider) >> 31);
	}
	return value;
}

[[nodiscard]] TG_FORCE_INLINE Quad Zero() {
	return Quad();
}

[[nodiscard]] TG_FORCE_INLINE Quad Add(Quad a, Quad b) {
	for (auto i = 0; i != 4; ++i) {
		a.lane[i] += b.lane[i];
	}
	return a;
}

[[nodiscard]] TG_FORCE_INLINE Quad Sub(Quad a, Quad b) {
	for (auto i = 0; i != 4; ++i) {
		a.lane[i] -= b.lane[i];
	}
	return a;
}

[[nodiscard]] TG_FORCE_INLINE Quad Scale(Quad a, int by) {
	for (auto i = 0; i != 4; ++i) {
		a.lane[i] *= uint32(by);
	}
	return a;
}

[[nodiscard]] TG_FORCE_INLINE Quad Load(const uchar *pixel) {
	return Quad{ { pixel[0], pixel[1], pixel[2], pixel[3] } };
}

[[nodiscard]] TG_FORCE_INLINE uint32 Pack(Quad value) {
	return uchar(value.lane[0])
		| (uint32(uchar(value.lane[1])) << 8)
		| (uint32(uchar(value.lane[2])) << 16)
		| (uint32(uchar(value.lane[3])) << 24);
}

TG_FORCE_INLINE void Load4(const uchar *pixels, Quad *quads) {
	for (auto i = 0; i != 4; ++i) {
		quads[i] = Load(pixels + i * 4);
	}
}

TG_FORCE_INLINE void Store4KeepAlpha(uchar *pixels, const Quad *quads) {
	for (auto i = 0; i != 4; ++i) {
		const auto packed = Pack(quads[i]);
		pixels[i * 4] = uchar(packed);
		pixels[i * 4 + 1] = uchar(packed >> 8);
		pixels[i * 4 + 2] = uchar(packed >> 16);
	}
}

} // namespace Images::StackBlur


namespace Images::StackBlur {struct QuadStorage {alignas(Quad) uchar bytes[sizeof(Quad)];};}
namespace Images {
namespace StackBlur {

template <int Lanes, bool Contiguous>
TG_FORCE_INLINE void LoadLanes(const uchar *from, int laneStep, Quad *quads) {
	if constexpr (Contiguous) {
		Load4(from, quads);
	} else {
		for (auto lane = 0; lane != Lanes; ++lane) {
			quads[lane] = Load(from + lane * laneStep);
		}
	}
}

template <int Lanes, bool Contiguous, bool KeepAlpha>
TG_FORCE_INLINE void StoreLanes(uchar *to, int laneStep, const Quad *quads) {
	if constexpr (Contiguous && KeepAlpha) {
		Store4KeepAlpha(to, quads);
	} else {
		for (auto lane = 0; lane != Lanes; ++lane) {
			const auto packed = Pack(quads[lane]);
			const auto at = to + lane * laneStep;
			if constexpr (KeepAlpha) {
				at[0] = uchar(packed);
				at[1] = uchar(packed >> 8);
				at[2] = uchar(packed >> 16);
			} else {
				memcpy(at, &packed, 4);
			}
		}
	}
}

// One separable pass along count positions step bytes apart.
template <int Lanes, bool Contiguous, bool KeepAlpha>
void Pass(
		const uchar *source,
		uchar *destination,
		int count,
		int step,
		int laneStep,
		int radius,
		Divider divider,
		Quad *stack,
		const int *ahead) {
	const auto div = 2 * radius + 1;
	const auto radius_p1 = radius + 1;
	const auto last = count - 1;

	Quad insum[Lanes], outsum[Lanes], sum[Lanes], pixel[Lanes];
	for (auto lane = 0; lane != Lanes; ++lane) {
		insum[lane] = outsum[lane] = sum[lane] = Zero();
	}
	for (auto i = -radius; i != radius_p1; ++i) {
		const auto slot = stack + (i + radius) * Lanes;
		LoadLanes<Lanes, Contiguous>(
			source + std::clamp(i, 0, last) * step,
			laneStep,
			slot);
		const auto weight = radius_p1 - std::abs(i);
		for (auto lane = 0; lane != Lanes; ++lane) {
			sum[lane] = Add(sum[lane], Scale(slot[lane], weight));
			if (i > 0) {
				insum[lane] = Add(insum[lane], slot[lane]);
			} else {
				outsum[lane] = Add(outsum[lane], slot[lane]);
			}
		}
	}

	auto stackpointer = radius;
	auto stackstart = 0;
	for (auto i = 0; i != count; ++i) {
		Quad result[Lanes];
		for (auto lane = 0; lane != Lanes; ++lane) {
			result[lane] = Divide(sum[lane], divider);
		}
		StoreLanes<Lanes, Contiguous, KeepAlpha>(
			destination + i * step,
			laneStep,
			result);

		const auto out = stack + stackstart * Lanes;
		if (++stackstart == div) {
			stackstart = 0;
		}
		LoadLanes<Lanes, Contiguous>(source + ahead[i], laneStep, pixel);
		if (++stackpointer == div) {
			stackpointer = 0;
		}
		const auto in = stack + stackpointer * Lanes;

		for (auto lane = 0; lane != Lanes; ++lane) {
			sum[lane] = Sub(sum[lane], outsum[lane]);
			outsum[lane] = Sub(outsum[lane], out[lane]);
			out[lane] = pixel[lane];
			insum[lane] = Add(insum[lane], pixel[lane]);
			sum[lane] = Add(sum[lane], insum[lane]);
			outsum[lane] = Add(outsum[lane], in[lane]);
			insum[lane] = Sub(insum[lane], in[lane]);
		}
	}
}

} // namespace StackBlur

[[nodiscard]] QImage BlurLargeImage(QImage &&image, int radius) {
	const auto width = image.width();
	const auto height = image.height();
	if (width <= radius || height <= radius || radius < 1) {
		return std::move(image);
	}

	if (image.format() != QImage::Format_RGB32
		&& image.format() != QImage::Format_ARGB32_Premultiplied) {
		image = std::move(image).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
	}
	const auto pixels = image.bits();
	const auto stride = width * 4;
	const auto divider = StackBlur::MakeDivider(radius);
	constexpr auto kLanes = StackBlur::kLanes;

	auto storage = std::vector<StackBlur::QuadStorage>(
		size_t(2 * radius + 1) * kLanes);
	const auto stack = reinterpret_cast<StackBlur::Quad*>(storage.data());
	auto ahead = std::vector<int>(std::max(width, height));
	auto middle = std::make_unique_for_overwrite<uchar[]>(
		size_t(width) * height * 4);
	const auto blurred = middle.get();

	// Horizontally: lanes are rows, positions run along a row.
	for (auto x = 0; x != width; ++x) {
		ahead[x] = std::min(x + radius + 1, width - 1) * 4;
	}
	auto y = 0;
	for (; y + kLanes <= height; y += kLanes) {
		StackBlur::Pass<kLanes, false, false>(
			pixels + y * stride,
			blurred + y * stride,
			width,
			4,
			stride,
			radius,
			divider,
			stack,
			ahead.data());
	}
	for (; y != height; ++y) {
		StackBlur::Pass<1, false, false>(
			pixels + y * stride,
			blurred + y * stride,
			width,
			4,
			stride,
			radius,
			divider,
			stack,
			ahead.data());
	}

	// Vertically: lanes are neighbouring columns, so they load and store whole.
	for (auto y = 0; y != height; ++y) {
		ahead[y] = std::min(y + radius + 1, height - 1) * stride;
	}
	auto x = 0;
	for (; x + kLanes <= width; x += kLanes) {
		StackBlur::Pass<kLanes, true, true>(
			blurred + x * 4,
			pixels + x * 4,
			height,
			stride,
			4,
			radius,
			divider,
			stack,
			ahead.data());
	}
	for (; x != width; ++x) {
		StackBlur::Pass<1, false, true>(
			blurred + x * 4,
			pixels + x * 4,
			height,
			stride,
			4,
			radius,
			divider,
			stack,
			ahead.data());
	}

	return std::move(image);
}

}
namespace style {
void colorizeImage(
		const QImage &src,
		const QColor &color,
		not_null<QImage*> outResult,
		QRect srcRect = {},
		QPoint dstPoint = {},
		bool useAlpha = false) {
	// In background_box ColorizePattern we use the fact that
	// colorizeImage takes only first byte of the mask, so it
	// could be used for wallpaper patterns, which have values
	// in ranges (0, 0, 0, 0) to (0, 0, 0, 255) (only 'alpha').
	if (srcRect.isNull()) {
		srcRect = src.rect();
	} else {
		Assert(src.rect().contains(srcRect));
	}
	auto width = srcRect.width();
	auto height = srcRect.height();
	Assert(outResult->rect().contains(QRect(dstPoint, srcRect.size())));
	outResult->detach();

	auto pattern = anim::shifted(color);

	constexpr auto resultIntsPerPixel = 1;
	auto resultIntsPerLine = (outResult->bytesPerLine() >> 2);
	auto resultIntsAdded = resultIntsPerLine - width * resultIntsPerPixel;
	auto resultInts = reinterpret_cast<uint32*>(outResult->bits())
		+ (dstPoint.y() * resultIntsPerLine)
		+ (dstPoint.x() * resultIntsPerPixel);
	Assert(resultIntsAdded >= 0);
	Assert(outResult->depth()
		== static_cast<int>((resultIntsPerPixel * sizeof(uint32)) << 3));
	Assert(outResult->bytesPerLine() == (resultIntsPerLine << 2));

	auto maskBytesPerPixel = (src.depth() >> 3);
	auto maskBytesPerLine = src.bytesPerLine();
	auto maskBytesAdded = maskBytesPerLine - width * maskBytesPerPixel;
	auto maskBytes = src.constBits()
		+ (srcRect.y() * maskBytesPerLine)
		+ (srcRect.x() * maskBytesPerPixel)
		+ (useAlpha ? 3 : 0);
	Assert(maskBytesAdded >= 0);
	Assert(src.depth() == (maskBytesPerPixel << 3));
	for (int y = 0; y != height; ++y) {
		for (int x = 0; x != width; ++x) {
			auto maskOpacity = static_cast<anim::ShiftedMultiplier>(*maskBytes) + 1;
			*resultInts = anim::unshifted(pattern * maskOpacity);
			maskBytes += maskBytesPerPixel;
			resultInts += resultIntsPerPixel;
		}
		maskBytes += maskBytesAdded;
		resultInts += resultIntsAdded;
	}

	outResult->setDevicePixelRatio(src.devicePixelRatio());
}
[[nodiscard]] inline QImage colorizeImage(
		const QImage &src,
		const QColor &color,
		QRect srcRect = QRect()) {
	if (srcRect.isNull()) {
		srcRect = src.rect();
	}
	auto result = QImage(
		srcRect.size(),
		QImage::Format_ARGB32_Premultiplied);
	colorizeImage(src, color, &result, srcRect);
	return result;
}
}
/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/


using ::QColor;

namespace Ui {

struct Lab {
	float64 lightness = 0.;
	float64 a = 0.;
	float64 b = 0.;
};

[[nodiscard]] float64 CountContrast(const QColor &a, const QColor &b);
[[nodiscard]] float64 CountPerceivedBrightness(const QColor &color);
[[nodiscard]] bool IsLightBackground(const QColor &background);

[[nodiscard]] Lab ToLab(const QColor &color);
[[nodiscard]] float64 Chroma(const Lab &lab);
[[nodiscard]] float64 Hue(const Lab &lab);
[[nodiscard]] QColor FromLch(float64 lightness, float64 chroma, float64 hue);

} // namespace Ui

/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/



namespace Ui {
namespace {

constexpr auto kGamutIterations = 30;
constexpr auto kGamutEpsilon = 1e-4;

[[nodiscard]] float64 ToLinear(int channel) {
	const auto value = channel / 255.;
	return (value <= 0.04045)
		? (value / 12.92)
		: std::pow((value + 0.055) / 1.055, 2.4);
}

[[nodiscard]] float64 FromLinear(float64 value) {
	value = std::clamp(value, 0., 1.);
	return (value <= 0.0031308)
		? (12.92 * value)
		: (1.055 * std::pow(value, 1. / 2.4) - 0.055);
}

[[nodiscard]] std::array<float64, 3> LinearFromLch(
		float64 lightness,
		float64 chroma,
		float64 hue) {
	const auto radians = hue * M_PI / 180.;
	const auto a = chroma * std::cos(radians);
	const auto b = chroma * std::sin(radians);
	const auto l = lightness + 0.3963377774 * a + 0.2158037573 * b;
	const auto m = lightness - 0.1055613458 * a - 0.0638541728 * b;
	const auto s = lightness - 0.0894841775 * a - 1.2914855480 * b;
	const auto l3 = l * l * l;
	const auto m3 = m * m * m;
	const auto s3 = s * s * s;
	return {
		4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3,
		-1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3,
		-0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3,
	};
}

[[nodiscard]] bool InGamut(float64 lightness, float64 chroma, float64 hue) {
	for (const auto value : LinearFromLch(lightness, chroma, hue)) {
		if (value < -kGamutEpsilon || value > 1. + kGamutEpsilon) {
			return false;
		}
	}
	return true;
}

} // namespace

// https://stackoverflow.com/a/9733420
float64 CountContrast(const QColor &a, const QColor &b) {
	const auto luminance = [](const QColor &c) {
		const auto map = [](double value) {
			return (value <= 0.03928)
				? (value / 12.92)
				: std::pow((value + 0.055) / 1.055, 2.4);
		};
		return map(c.redF()) * 0.2126
			+ map(c.greenF()) * 0.7152
			+ map(c.blueF()) * 0.0722;
	};
	const auto luminance1 = luminance(a);
	const auto luminance2 = luminance(b);
	const auto brightest = std::max(luminance1, luminance2);
	const auto darkest = std::min(luminance1, luminance2);
	return (brightest + 0.05) / (darkest + 0.05);
}

float64 CountPerceivedBrightness(const QColor &color) {
	return (color.red() * 0.2126
		+ color.green() * 0.7152
		+ color.blue() * 0.0722) / 255.;
}

bool IsLightBackground(const QColor &background) {
	constexpr auto kLightBrightness = 0.72;
	return CountPerceivedBrightness(background) > kLightBrightness;
}

Lab ToLab(const QColor &color) {
	const auto r = ToLinear(color.red());
	const auto g = ToLinear(color.green());
	const auto b = ToLinear(color.blue());
	const auto l = std::cbrt(
		0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
	const auto m = std::cbrt(
		0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
	const auto s = std::cbrt(
		0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
	return {
		.lightness = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
		.a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
		.b = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s,
	};
}

float64 Chroma(const Lab &lab) {
	return std::hypot(lab.a, lab.b);
}

float64 Hue(const Lab &lab) {
	const auto result = std::fmod(
		std::atan2(lab.b, lab.a) * 180. / M_PI,
		360.);
	return (result < 0.) ? (result + 360.) : result;
}

QColor FromLch(float64 lightness, float64 chroma, float64 hue) {
	if (!InGamut(lightness, chroma, hue)) {
		auto low = 0.;
		auto high = chroma;
		for (auto i = 0; i != kGamutIterations; ++i) {
			const auto middle = (low + high) / 2.;
			if (InGamut(lightness, middle, hue)) {
				low = middle;
			} else {
				high = middle;
			}
		}
		chroma = low;
	}
	const auto rgb = LinearFromLch(lightness, chroma, hue);
	const auto channel = [](float64 value) {
		return int(std::round(FromLinear(value) * 255.));
	};
	return QColor(channel(rgb[0]), channel(rgb[1]), channel(rgb[2]));
}

} // namespace Ui


// Primary peer_qr_layer/emoji_field/gift_field with explicit Qt/media adapters.
namespace qr_field_port {
template<class T>using Fn=std::function<T>;
namespace ranges {
using namespace std::ranges;
using std::identity;
template<class R,class V>bool contains(const R& r,const V& v){return std::ranges::find(r,v)!=std::ranges::end(r);}
struct ToVector{};inline constexpr ToVector to_vector;
template<class R>auto operator|(R&& range,ToVector){using T=std::ranges::range_value_t<R>;std::vector<T> out;for(auto&& item:range)out.push_back(item);return out;}
}
namespace base {template<class T>T take(T& value){return std::exchange(value,T{});}}
namespace crl {using time=qint64;time now(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}}
namespace anim {
inline thread_local bool disabled=false;
bool Disabled(){return disabled;}
using native_peer_qr_source::anim::sineInOut;
using native_peer_qr_source::anim::easeOutCubic;
double easeInCubic(double delta,double t){return delta*t*t*t;}
double easeOutBack(double delta,double t){const auto x=t-1.;return delta*(x*x*((1.70158+1.)*x+1.70158)+1.);}
}
namespace style {inline thread_local int ratio=1;int DevicePixelRatio(){return ratio;}}
namespace st {
constexpr int peerQrLayerGlideMax=900,peerQrLayerGlideBrake=9;
constexpr int peerQrEmojiSkipX=80,peerQrEmojiSkipY=66,peerQrEmojiSize=32,peerQrEmojiOffsetMin=3,peerQrEmojiOffsetMax=10,peerQrEmojiBob=3;
constexpr int peerQrGiftModelSize=78,peerQrGiftModelSkipX=150,peerQrGiftModelSkipY=132,peerQrGiftModelOffset=16,peerQrGiftSymbolSize=20,peerQrGiftSymbolSkipX=39,peerQrGiftSymbolSkipY=33,peerQrGiftSymbolJitterX=17,peerQrGiftSymbolJitterY=14;
struct Color {QColor c=Qt::black;};inline const Color defaultForeground;inline const Color*windowFg=&defaultForeground;
}
namespace Ui::Text {
struct MarkedContext {Fn<void()> repaint;};
// Source field algorithms use only width/ready/paint. The host supplies media
// readiness and painting, including paused/first-frame state, through this ABI.
struct EmojiPaintContext {QColor textColor;QSize size;qint64 now=0;double scale=1.;QPoint position;bool paused=false,scaled=false;struct Internal {bool colorized=false,forceFirstFrame=false,forceLastFrame=false,overrideFirstWithLastFrame=false;}internal;};
class CustomEmoji {public:virtual ~CustomEmoji()=default;virtual int width()const=0;virtual bool ready()const=0;virtual void paint(QPainter&,const EmojiPaintContext&)=0;};
}

namespace layer {
using namespace Ui;

struct PeerQrLayerPlace {
	QPointF position;
	float64 scale = 1.;
};

struct PeerQrLayerFalloff {
	QRectF area;
	float64 band = 0.;

	[[nodiscard]] PeerQrLayerPlace place(QPointF flat) const;
	[[nodiscard]] QRectF reach(float64 margin) const;
};

class PeerQrLayerMotion final {
public:
	void press(QPointF position, crl::time now);
	void move(QPointF position, crl::time now);
	void release(crl::time now, bool glide);
	void advance(crl::time now, crl::time elapsed, float64 driftSpeed);

	[[nodiscard]] QPointF offset() const;
	[[nodiscard]] bool pressed() const;
	[[nodiscard]] bool animating() const;

private:
	struct Sample {
		crl::time time = 0;
		QPointF position;
	};
	struct Glide {
		QPointF from;
		QPointF direction;
		float64 speed = 0.;
		crl::time startedAt = 0;
		crl::time duration = 0;
	};

	[[nodiscard]] QPointF releaseVelocity(crl::time now) const;
	[[nodiscard]] float64 driftScale(crl::time now) const;
	void advanceGlide(crl::time now);

	QPointF _offset;
	QPointF _pressPosition;
	QPointF _pressOffset;
	std::vector<Sample> _samples;
	std::optional<Glide> _glide;
	crl::time _restSince = 0;
	crl::time _driftElapsed = 0;
	bool _pressed = false;
	bool _dragging = false;

};

} // namespace Ui

namespace layer {
using namespace Ui;
namespace {

constexpr auto kFalloffMin = 0.15;
constexpr auto kTableSize = 64;
constexpr auto kHeading = 225.;
constexpr auto kWanderAmplitude = 1.2;
constexpr auto kWanderSpeed = 0.025;
constexpr auto kWanderSlowAmplitude = 0.6;
constexpr auto kWanderSlowSpeed = 0.016;
constexpr auto kWanderSlowPhase = 1.;
constexpr auto kDriftStep = crl::time(1000);
constexpr auto kGlideHalfLife = crl::time(250);
constexpr auto kVelocityWindow = crl::time(100);
constexpr auto kStopGap = crl::time(40);
constexpr auto kDriftResumeDelay = crl::time(1700);
constexpr auto kDriftResumeRamp = crl::time(500);

using Table = std::array<float64, kTableSize + 1>;

struct AxisPlace {
	float64 screen = 0.;
	float64 factor = 1.;
};

[[nodiscard]] float64 Factor(float64 t) {
	const auto u = std::clamp(t, 0., 1.);
	return kFalloffMin + (1. - kFalloffMin) * u * u * (3. - 2. * u);
}

[[nodiscard]] Table BuildTable() {
	auto result = Table();
	const auto step = 1. / kTableSize;
	for (auto i = kTableSize; i != 0; --i) {
		const auto till = i * step;
		const auto from = till - step;
		const auto simpson = 1. / Factor(from)
			+ 4. / Factor(from + step / 2.)
			+ 1. / Factor(till);
		result[i - 1] = result[i] + simpson * step / 6.;
	}
	return result;
}

[[nodiscard]] const Table &Integrals() {
	static const auto result = BuildTable();
	return result;
}

[[nodiscard]] float64 Integral(float64 t) {
	const auto &table = Integrals();
	const auto position = std::clamp(t, 0., 1.) * kTableSize;
	const auto index = std::min(int(position), kTableSize - 1);
	const auto fraction = position - index;
	return table[index] + (table[index + 1] - table[index]) * fraction;
}

[[nodiscard]] float64 IntegralInverse(float64 value) {
	const auto &table = Integrals();
	const auto i = ranges::lower_bound(table, value, ranges::greater());
	const auto till = std::clamp(int(i - begin(table)), 1, kTableSize);
	const auto from = till - 1;
	const auto span = table[from] - table[till];
	const auto fraction = (span > 0.) ? ((table[from] - value) / span) : 0.;
	return (from + std::clamp(fraction, 0., 1.)) / kTableSize;
}

[[nodiscard]] float64 K(float64 d, float64 band) {
	if (d >= band) {
		return band - d;
	} else if (d >= 0.) {
		return band * Integral(d / band);
	}
	return band * Integrals().front() - d / kFalloffMin;
}

[[nodiscard]] float64 KInverse(float64 value, float64 band) {
	const auto edge = band * Integrals().front();
	if (value <= 0.) {
		return band - value;
	} else if (value <= edge) {
		return band * IntegralInverse(value / band);
	}
	return (edge - value) * kFalloffMin;
}

// WHY: the factor follows the on-screen distance from the side, not the
// layer one, so the measured size curve holds wherever an item is dragged.
[[nodiscard]] AxisPlace MapAxis(
		float64 flat,
		float64 center,
		float64 half,
		float64 band) {
	if (band <= 0.) {
		return { .screen = flat };
	}
	const auto shift = flat - center;
	const auto d = KInverse(std::abs(shift) + K(half, band), band);
	const auto distance = half - d;
	return {
		.screen = center + ((shift < 0.) ? -distance : distance),
		.factor = (d >= 0.) ? Factor(d / band) : kFalloffMin,
	};
}

[[nodiscard]] float64 GlideRate() {
	return std::log(2.) * 1000. / kGlideHalfLife;
}

} // namespace

PeerQrLayerPlace PeerQrLayerFalloff::place(QPointF flat) const {
	const auto center = area.center();
	const auto x = MapAxis(flat.x(), center.x(), area.width() / 2., band);
	const auto y = MapAxis(flat.y(), center.y(), area.height() / 2., band);
	return {
		.position = QPointF(x.screen, y.screen),
		.scale = x.factor * y.factor,
	};
}

QRectF PeerQrLayerFalloff::reach(float64 margin) const {
	const auto flatHalf = [&](float64 half) {
		return K(0., band) - K(half, band) + margin;
	};
	const auto x = flatHalf(area.width() / 2.);
	const auto y = flatHalf(area.height() / 2.);
	const auto center = area.center();
	return QRectF(center.x() - x, center.y() - y, 2. * x, 2. * y);
}

void PeerQrLayerMotion::press(QPointF position, crl::time now) {
	advanceGlide(now);
	if (base::take(_glide)) {
		_restSince = now;
	}
	_pressPosition = position;
	_pressOffset = _offset;
	_samples.clear();
	_samples.push_back({ .time = now, .position = position });
	_pressed = true;
	_dragging = false;
}

void PeerQrLayerMotion::move(QPointF position, crl::time now) {
	if (!_pressed) {
		return;
	} else if (!_dragging && position != _pressPosition) {
		_dragging = true;
		_pressOffset = _offset;
	}
	if (_dragging) {
		_offset = _pressOffset + (position - _pressPosition);
	}
	_samples.push_back({ .time = now, .position = position });
	_samples.erase(
		begin(_samples),
		ranges::lower_bound(
			_samples,
			now - kVelocityWindow,
			ranges::less(),
			&Sample::time));
}

void PeerQrLayerMotion::release(crl::time now, bool glide) {
	if (!base::take(_pressed) || !base::take(_dragging)) {
		return;
	}
	const auto velocity = glide ? releaseVelocity(now) : QPointF();
	const auto speed = std::hypot(velocity.x(), velocity.y());
	if (speed <= 0.) {
		_restSince = now;
		return;
	}
	const auto rate = GlideRate();
	const auto start = std::min(speed, float64(st::peerQrLayerGlideMax));
	const auto brake = float64(st::peerQrLayerGlideBrake);
	const auto seconds = std::log(1. + rate * start / brake) / rate;
	_glide = Glide{
		.from = _offset,
		.direction = velocity / speed,
		.speed = start,
		.startedAt = now,
		.duration = crl::time(seconds * 1000.),
	};
}

void PeerQrLayerMotion::advance(
		crl::time now,
		crl::time elapsed,
		float64 driftSpeed) {
	advanceGlide(now);
	if (elapsed < _driftElapsed) {
		_driftElapsed = elapsed;
	}
	const auto scale = driftScale(now);
	while (_driftElapsed < elapsed) {
		const auto step = std::min(elapsed - _driftElapsed, kDriftStep);
		const auto middle = (_driftElapsed + step / 2.) / 1000.;
		const auto wander = kWanderAmplitude * std::sin(kWanderSpeed * middle)
			+ kWanderSlowAmplitude * std::sin(
				kWanderSlowSpeed * middle + kWanderSlowPhase);
		const auto heading = kHeading * M_PI / 180. + wander;
		_offset += QPointF(std::cos(heading), std::sin(heading))
			* (driftSpeed * step / 1000. * scale);
		_driftElapsed += step;
	}
}

QPointF PeerQrLayerMotion::offset() const {
	return _offset;
}

bool PeerQrLayerMotion::pressed() const {
	return _pressed;
}

bool PeerQrLayerMotion::animating() const {
	return _dragging || _glide.has_value();
}

QPointF PeerQrLayerMotion::releaseVelocity(crl::time now) const {
	const auto from = ranges::lower_bound(
		_samples,
		now - kVelocityWindow,
		ranges::less(),
		&Sample::time);
	if (end(_samples) - from < 2) {
		return QPointF();
	}
	const auto &first = *from;
	const auto &last = _samples.back();
	if (last.time < now - kStopGap || last.time == first.time) {
		return QPointF();
	}
	return (last.position - first.position)
		* (1000. / (last.time - first.time));
}

float64 PeerQrLayerMotion::driftScale(crl::time now) const {
	if (_dragging || _glide) {
		return 0.;
	} else if (!_restSince) {
		return 1.;
	}
	const auto resumeAt = _restSince + kDriftResumeDelay;
	if (now <= resumeAt) {
		return 0.;
	}
	const auto progress = float64(now - resumeAt) / kDriftResumeRamp;
	return anim::sineInOut(1., std::min(progress, 1.));
}

void PeerQrLayerMotion::advanceGlide(crl::time now) {
	if (!_glide) {
		return;
	}
	const auto &glide = *_glide;
	const auto rate = GlideRate();
	const auto terminal = st::peerQrLayerGlideBrake / rate;
	const auto passed = std::clamp(
		now - glide.startedAt,
		crl::time(),
		glide.duration);
	const auto t = passed / 1000.;
	const auto distance = (glide.speed + terminal)
		* (1. - std::exp(-rate * t))
		/ rate
		- terminal * t;
	_offset = glide.from + glide.direction * distance;
	if (passed >= glide.duration) {
		_restSince = glide.startedAt + glide.duration;
		_glide = std::nullopt;
	}
}

} // namespace Ui

namespace Ui {using layer::PeerQrLayerPlace;
using layer::PeerQrLayerFalloff;
using layer::PeerQrLayerMotion;}

namespace emoji_field {
using namespace Ui;

[[nodiscard]] uint32 PeerQrHash(uint32 value);
[[nodiscard]] uint32 PeerQrNodeHash(int row, int column, uint32 salt);
[[nodiscard]] QImage PeerQrRenderStill(
	not_null<Text::CustomEmoji*> art,
	int frameSize,
	QColor textColor);
void PeerQrApplyItemTransform(
	QPainter &p,
	const QTransform &base,
	QPointF center,
	float64 rotation,
	float64 size,
	float64 frame);
[[nodiscard]] std::optional<PeerQrLayerPlace> PeerQrPlaceItem(
	const PeerQrLayerFalloff &falloff,
	QPointF flat,
	float64 size);
[[nodiscard]] QRectF PeerQrCardCull(QRectF card);
[[nodiscard]] bool PeerQrCovered(
	const QRectF &cull,
	QPointF center,
	float64 size);

using PeerQrEmojiFactory = Fn<std::unique_ptr<Text::CustomEmoji>(
	QStringView,
	const Text::MarkedContext &)>;

struct PeerQrEmojiSource {
	PeerQrEmojiFactory factory;
	int frameSize = 0;
};

struct PeerQrEmojiMetrics {
	float64 skipX = 0.;
	float64 skipY = 0.;
	float64 size = 0.;
	float64 offsetMin = 0.;
	float64 offsetMax = 0.;
	float64 bob = 0.;

	[[nodiscard]] static PeerQrEmojiMetrics Live();
};

struct PeerQrEmojiRest {
	std::vector<QImage> stills;
	PeerQrEmojiMetrics metrics;
};

void PaintPeerQrEmojiRest(
	QPainter &p,
	const PeerQrLayerFalloff &falloff,
	QPointF origin,
	QRectF card,
	const PeerQrEmojiRest &rest);

enum class PeerQrEmojiChange {
	Instant,
	Swap,
	Entry,
};

struct PeerQrEmojiPaint {
	PeerQrLayerFalloff falloff;
	QPointF origin;
	QRectF card;
	crl::time now = 0;
	crl::time elapsed = 0;
	bool paused = false;
};

class PeerQrEmojiField final {
public:
	PeerQrEmojiField(PeerQrEmojiSource source, Fn<void()> repaint);
	~PeerQrEmojiField();

	void setSource(PeerQrEmojiSource source);
	void setPicks(
		std::vector<QString> keys,
		PeerQrEmojiChange change,
		crl::time now);
	void startEntry(crl::time now);
	void setTextColor(QColor color);
	void paint(QPainter &p, const PeerQrEmojiPaint &args);

	[[nodiscard]] bool animating(crl::time now) const;
	[[nodiscard]] PeerQrEmojiRest prepareRest(
		PeerQrEmojiMetrics metrics) const;

private:
	struct Pick {
		QString key;
		std::unique_ptr<Text::CustomEmoji> emoji;
		crl::time readyAt = 0;
	};

	[[nodiscard]] std::unique_ptr<Text::CustomEmoji> createEmoji(
		const QString &key) const;
	[[nodiscard]] const Pick *findPick(const QString &key) const;
	void refreshReady(crl::time now);
	void finishSwap();

	PeerQrEmojiSource _source;
	const Fn<void()> _repaint;
	std::vector<Pick> _picks;
	std::vector<QString> _previous;
	std::vector<Pick> _leaving;
	crl::time _changedAt = 0;
	std::optional<crl::time> _entryAt;
	QColor _textColor;

};

} // namespace Ui

namespace emoji_field {
using namespace Ui;
namespace {

constexpr auto kEmptyShare = 0.2;
constexpr auto kBigTier = 1.17;
constexpr auto kSmallTier = 0.9;
constexpr auto kNodeScaleMin = 0.92;
constexpr auto kNodeScaleMax = 1.08;
constexpr auto kTiltMax = 13.;
constexpr auto kSwayAngle = 4.;
constexpr auto kSwaySpeed = 0.3;
constexpr auto kBobSpeed = 0.45;
constexpr auto kScaleCutoff = 0.05;
constexpr auto kCardShrink = 0.03;
constexpr auto kEntryStagger = crl::time(60);
constexpr auto kPopDuration = crl::time(315);
constexpr auto kShrinkDuration = crl::time(180);
constexpr auto kPopDelay = crl::time(135);
constexpr auto kSwapStagger = crl::time(300);
constexpr auto kSwapDuration = kSwapStagger
	+ std::max(kShrinkDuration, kPopDelay + kPopDuration);

enum class Salt : uint32 {
	Empty = 1,
	Scale,
	Tilt,
	Radius,
	Angle,
	Sway,
	Bob,
	Delay,
};

struct Tile {
	QPointF center;
	float64 size = 0.;
	float64 rotation = 0.;
	float64 delay = 0.;
	int row = 0;
	int column = 0;
	int pick = 0;
};

[[nodiscard]] float64 NodeRandom(int row, int column, Salt salt) {
	return PeerQrNodeHash(row, column, uint32(salt)) / 4294967296.;
}

[[nodiscard]] int PickIndex(int row, int column, int count) {
	const auto q = column - (row - (row & 1)) / 2;
	const auto index = (q - row) % count;
	return (index < 0) ? (index + count) : index;
}

template <typename Callback>
void EnumerateTiles(
		const PeerQrLayerFalloff &falloff,
		QPointF origin,
		const PeerQrEmojiMetrics &metrics,
		int count,
		float64 seconds,
		Callback &&callback) {
	if (count <= 0 || metrics.skipX <= 0. || metrics.skipY <= 0.) {
		return;
	}
	const auto reach = falloff.reach(metrics.offsetMax
		+ metrics.bob
		+ metrics.size * kBigTier * kNodeScaleMax / 2.);
	const auto rowFrom = int(std::ceil(
		(reach.top() - origin.y()) / metrics.skipY));
	const auto rowTill = int(std::floor(
		(reach.bottom() - origin.y()) / metrics.skipY));
	for (auto row = rowFrom; row <= rowTill; ++row) {
		const auto odd = (row & 1) != 0;
		const auto shift = odd ? 0.5 : 0.;
		const auto tier = odd ? kSmallTier : kBigTier;
		const auto columnFrom = int(std::ceil(
			(reach.left() - origin.x()) / metrics.skipX - shift));
		const auto columnTill = int(std::floor(
			(reach.right() - origin.x()) / metrics.skipX - shift));
		for (auto column = columnFrom; column <= columnTill; ++column) {
			const auto random = [&](Salt salt) {
				return NodeRandom(row, column, salt);
			};
			if (random(Salt::Empty) < kEmptyShare) {
				continue;
			}
			const auto spread = metrics.offsetMax - metrics.offsetMin;
			const auto radius = metrics.offsetMin
				+ spread * random(Salt::Radius);
			const auto angle = 2. * M_PI * random(Salt::Angle);
			const auto bob = metrics.bob * std::sin(
				kBobSpeed * seconds + 2. * M_PI * random(Salt::Bob));
			const auto flat = origin + QPointF(
				(column + shift) * metrics.skipX + radius * std::cos(angle),
				row * metrics.skipY + radius * std::sin(angle) + bob);
			const auto scale = kNodeScaleMin
				+ (kNodeScaleMax - kNodeScaleMin) * random(Salt::Scale);
			const auto size = metrics.size * tier * scale;
			const auto place = PeerQrPlaceItem(falloff, flat, size);
			if (!place) {
				continue;
			}
			const auto tilt = kTiltMax * (2. * random(Salt::Tilt) - 1.);
			const auto sway = kSwayAngle * std::sin(
				kSwaySpeed * seconds + 2. * M_PI * random(Salt::Sway));
			callback(Tile{
				.center = place->position,
				.size = size * place->scale,
				.rotation = tilt + sway,
				.delay = random(Salt::Delay),
				.row = row,
				.column = column,
				.pick = PickIndex(row, column, count),
			});
		}
	}
}

[[nodiscard]] float64 PopScale(crl::time now, crl::time start) {
	if (now <= start) {
		return 0.;
	} else if (now >= start + kPopDuration) {
		return 1.;
	}
	return anim::easeOutBack(1., float64(now - start) / kPopDuration);
}

[[nodiscard]] float64 ShrinkScale(crl::time now, crl::time start) {
	if (now <= start) {
		return 1.;
	} else if (now >= start + kShrinkDuration) {
		return 0.;
	}
	return 1. - anim::easeInCubic(1., float64(now - start) / kShrinkDuration);
}

} // namespace

uint32 PeerQrHash(uint32 value) {
	value ^= value >> 16;
	value *= 0x7FEB352DU;
	value ^= value >> 15;
	value *= 0x846CA68BU;
	value ^= value >> 16;
	return value;
}

uint32 PeerQrNodeHash(int row, int column, uint32 salt) {
	const auto seeded = PeerQrHash(salt * 0x9E3779B9U + uint32(row));
	return PeerQrHash(seeded ^ (uint32(column) * 0x85EBCA6BU));
}

QImage PeerQrRenderStill(
		not_null<Text::CustomEmoji*> art,
		int frameSize,
		QColor textColor) {
	const auto ratio = style::DevicePixelRatio();
	auto result = QImage(
		QSize(frameSize, frameSize) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	art->paint(p, {
		.textColor = textColor,
		.internal = { .forceFirstFrame = true },
	});
	p.end();
	return result;
}

void PeerQrApplyItemTransform(
		QPainter &p,
		const QTransform &base,
		QPointF center,
		float64 rotation,
		float64 size,
		float64 frame) {
	auto transform = base;
	transform.translate(center.x(), center.y());
	transform.rotate(rotation);
	transform.scale(size / frame, size / frame);
	transform.translate(-frame / 2., -frame / 2.);
	p.setTransform(transform);
}

std::optional<PeerQrLayerPlace> PeerQrPlaceItem(
		const PeerQrLayerFalloff &falloff,
		QPointF flat,
		float64 size) {
	const auto place = falloff.place(flat);
	if (place.scale < kScaleCutoff) {
		return std::nullopt;
	}
	const auto extent = size * place.scale / M_SQRT2;
	const auto bounds = QRectF(
		place.position - QPointF(extent, extent),
		QSizeF(2. * extent, 2. * extent));
	if (!bounds.intersects(falloff.area)) {
		return std::nullopt;
	}
	return place;
}

QRectF PeerQrCardCull(QRectF card) {
	const auto x = card.width() * kCardShrink / 2.;
	const auto y = card.height() * kCardShrink / 2.;
	return card.marginsRemoved({ x, y, x, y });
}

// WHY: the card's corner radius is unknown here; a tile inside the ellipse
// inscribed in the dipped card is covered for any reasonable radius.
bool PeerQrCovered(const QRectF &cull, QPointF center, float64 size) {
	if (cull.isEmpty()) {
		return false;
	}
	const auto radius = size / M_SQRT2;
	const auto middle = cull.center();
	const auto x = (std::abs(center.x() - middle.x()) + radius)
		/ (cull.width() / 2.);
	const auto y = (std::abs(center.y() - middle.y()) + radius)
		/ (cull.height() / 2.);
	return (x * x + y * y) <= 1.;
}

PeerQrEmojiMetrics PeerQrEmojiMetrics::Live() {
	return {
		.skipX = float64(st::peerQrEmojiSkipX),
		.skipY = float64(st::peerQrEmojiSkipY),
		.size = float64(st::peerQrEmojiSize),
		.offsetMin = float64(st::peerQrEmojiOffsetMin),
		.offsetMax = float64(st::peerQrEmojiOffsetMax),
		.bob = float64(st::peerQrEmojiBob),
	};
}

void PaintPeerQrEmojiRest(
		QPainter &p,
		const PeerQrLayerFalloff &falloff,
		QPointF origin,
		QRectF card,
		const PeerQrEmojiRest &rest) {
	const auto count = int(rest.stills.size());
	if (!count) {
		return;
	}
	const auto cull = PeerQrCardCull(card);
	p.save();
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	const auto base = p.transform();
	const auto paint = [&](const Tile &tile) {
		const auto &still = rest.stills[tile.pick];
		if (still.isNull() || PeerQrCovered(cull, tile.center, tile.size)) {
			return;
		}
		const auto frame = QRectF(QPointF(), QSizeF(still.size()));
		PeerQrApplyItemTransform(
			p,
			base,
			tile.center,
			tile.rotation,
			tile.size,
			frame.width());
		p.drawImage(frame, still);
	};
	EnumerateTiles(falloff, origin, rest.metrics, count, 0., paint);
	p.restore();
}

PeerQrEmojiField::PeerQrEmojiField(
	PeerQrEmojiSource source,
	Fn<void()> repaint)
: _source(std::move(source))
, _repaint(std::move(repaint))
, _textColor(st::windowFg->c) {
}

PeerQrEmojiField::~PeerQrEmojiField() = default;

void PeerQrEmojiField::setSource(PeerQrEmojiSource source) {
	const auto resized = (_source.frameSize != source.frameSize);
	_source = std::move(source);
	auto created = false;
	for (auto &pick : _picks) {
		if (!pick.emoji) {
			pick.emoji = createEmoji(pick.key);
			created = created || (pick.emoji != nullptr);
		}
	}
	if ((created || resized) && _repaint) {
		_repaint();
	}
}

void PeerQrEmojiField::setPicks(
		std::vector<QString> keys,
		PeerQrEmojiChange change,
		crl::time now) {
	auto unique = std::vector<QString>();
	unique.reserve(keys.size());
	for (auto &key : keys) {
		if (!ranges::contains(unique, key)) {
			unique.push_back(std::move(key));
		}
	}
	const auto same = ranges::equal(
		unique,
		_picks,
		ranges::equal_to(),
		ranges::identity(),
		&Pick::key);
	if (same && change != PeerQrEmojiChange::Entry) {
		return;
	}
	auto previous = _picks
		| ranges::views::transform(&Pick::key)
		| ranges::to_vector;
	auto removed = base::take(_picks);
	const auto take = [&](std::vector<Pick> &from, const QString &key) {
		const auto i = ranges::find(from, key, &Pick::key);
		if (i == end(from)) {
			return false;
		}
		_picks.push_back(std::move(*i));
		from.erase(i);
		return true;
	};
	for (const auto &key : unique) {
		if (!take(removed, key) && !take(_leaving, key)) {
			_picks.push_back({ .key = key, .emoji = createEmoji(key) });
		}
	}
	const auto settled = now - kEntryStagger - kPopDuration;
	const auto instant = (change == PeerQrEmojiChange::Instant);
	const auto readyAt = instant ? settled : now;
	for (auto &pick : _picks) {
		if (pick.readyAt) {
			pick.readyAt = std::min(pick.readyAt, readyAt);
		} else if (pick.emoji && pick.emoji->ready()) {
			pick.readyAt = readyAt;
		}
	}
	if (change == PeerQrEmojiChange::Swap) {
		_previous = std::move(previous);
		_leaving = std::move(removed);
		_changedAt = now;
		return;
	}
	finishSwap();
	_entryAt = std::nullopt;
	if (instant) {
		_entryAt = settled;
	}
}

void PeerQrEmojiField::startEntry(crl::time now) {
	if (!_entryAt) {
		finishSwap();
		_entryAt = now;
	}
}

void PeerQrEmojiField::setTextColor(QColor color) {
	_textColor = color;
}

void PeerQrEmojiField::paint(QPainter &p, const PeerQrEmojiPaint &args) {
	const auto metrics = PeerQrEmojiMetrics::Live();
	const auto now = args.now;
	refreshReady(now);
	if (_changedAt && now >= _changedAt + kSwapDuration) {
		finishSwap();
	}
	if (_picks.empty() || !_entryAt || _source.frameSize <= 0) {
		return;
	}
	const auto previous = _previous
		| ranges::views::transform([&](const QString &key) {
			return findPick(key);
		})
		| ranges::to_vector;
	const auto entryAt = *_entryAt;
	const auto instant = anim::Disabled();
	const auto frame = float64(_source.frameSize);
	const auto cull = PeerQrCardCull(args.card);
	const auto appearAt = [&](const Pick &pick, const Tile &tile) {
		return std::max(entryAt, pick.readyAt)
			+ crl::time(kEntryStagger * tile.delay);
	};
	p.save();
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	const auto base = p.transform();
	const auto draw = [&](const Pick &pick, const Tile &tile, float64 scale) {
		const auto size = tile.size * scale;
		if (!pick.emoji
			|| size <= 0.
			|| PeerQrCovered(cull, tile.center, size)) {
			return;
		}
		PeerQrApplyItemTransform(
			p,
			base,
			tile.center,
			tile.rotation,
			size,
			frame);
		pick.emoji->paint(p, {
			.textColor = _textColor,
			.now = now,
			.paused = args.paused,
		});
	};
	const auto paintTile = [&](const Tile &tile) {
		const auto &pick = _picks[tile.pick];
		const auto old = previous.empty()
			? nullptr
			: previous[PickIndex(tile.row, tile.column, int(previous.size()))];
		const auto changed = _changedAt && (old != &pick);
		const auto delayed = _changedAt
			+ crl::time(kSwapStagger * tile.delay);
		if (changed && old && old->readyAt && !instant) {
			draw(
				*old,
				tile,
				(PopScale(now, appearAt(*old, tile))
					* ShrinkScale(now, delayed)));
		}
		if (pick.readyAt) {
			const auto start = changed
				? std::max(appearAt(pick, tile), delayed + kPopDelay)
				: appearAt(pick, tile);
			draw(pick, tile, instant ? 1. : PopScale(now, start));
		}
	};
	EnumerateTiles(
		args.falloff,
		args.origin,
		metrics,
		int(_picks.size()),
		args.elapsed / 1000.,
		paintTile);
	p.restore();
}

bool PeerQrEmojiField::animating(crl::time now) const {
	if (_picks.empty() || anim::Disabled()) {
		return false;
	} else if (!_entryAt || (_changedAt && now < _changedAt + kSwapDuration)) {
		return true;
	}
	const auto entryAt = *_entryAt;
	return ranges::any_of(_picks, [&](const Pick &pick) {
		return pick.readyAt
			&& (now < std::max(entryAt, pick.readyAt)
				+ kEntryStagger
				+ kPopDuration);
	});
}

PeerQrEmojiRest PeerQrEmojiField::prepareRest(
		PeerQrEmojiMetrics metrics) const {
	auto stills = std::vector<QImage>();
	stills.reserve(_picks.size());
	for (const auto &pick : _picks) {
		const auto shown = pick.emoji
			&& pick.readyAt
			&& (_source.frameSize > 0);
		stills.push_back(shown
			? PeerQrRenderStill(pick.emoji.get(), _source.frameSize, _textColor)
			: QImage());
	}
	return { .stills = std::move(stills), .metrics = metrics };
}

std::unique_ptr<Text::CustomEmoji> PeerQrEmojiField::createEmoji(
		const QString &key) const {
	return _source.factory
		? _source.factory(key, Text::MarkedContext{ .repaint = _repaint })
		: nullptr;
}

const PeerQrEmojiField::Pick *PeerQrEmojiField::findPick(
		const QString &key) const {
	for (const auto list : { &_picks, &_leaving }) {
		const auto i = ranges::find(*list, key, &Pick::key);
		if (i != end(*list)) {
			return &*i;
		}
	}
	return nullptr;
}

void PeerQrEmojiField::refreshReady(crl::time now) {
	if (_source.frameSize <= 0) {
		return;
	}
	for (auto &pick : _picks) {
		if (pick.emoji && !pick.readyAt && pick.emoji->ready()) {
			pick.readyAt = now;
		}
	}
}

void PeerQrEmojiField::finishSwap() {
	_previous.clear();
	_leaving.clear();
	_changedAt = 0;
}

} // namespace Ui

namespace Ui {using emoji_field::PeerQrHash;
using emoji_field::PeerQrNodeHash;
using emoji_field::PeerQrRenderStill;
using emoji_field::PeerQrApplyItemTransform;
using emoji_field::PeerQrPlaceItem;
using emoji_field::PeerQrCardCull;
using emoji_field::PeerQrCovered;
using emoji_field::PeerQrEmojiFactory;
using emoji_field::PeerQrEmojiSource;
using emoji_field::PeerQrEmojiMetrics;
using emoji_field::PeerQrEmojiRest;
using emoji_field::PaintPeerQrEmojiRest;
using emoji_field::PeerQrEmojiChange;
using emoji_field::PeerQrEmojiPaint;
using emoji_field::PeerQrEmojiField;}

namespace gift_field {
using namespace Ui;

struct PeerQrGiftLook {
	uint64 id = 0;
	QString model;
	QString pattern;
	QColor patternColor;

	[[nodiscard]] explicit operator bool() const {
		return id != 0;
	}

	friend inline bool operator==(
		const PeerQrGiftLook &,
		const PeerQrGiftLook &) = default;
};

using PeerQrGiftArtFactory = Fn<std::unique_ptr<Text::CustomEmoji>(
	QStringView key,
	Fn<void()> repaint)>;

struct PeerQrGiftSource {
	PeerQrGiftArtFactory model;
	PeerQrGiftArtFactory pattern;
	int patternFrame = 0;
};

struct PeerQrGiftMetrics {
	float64 modelSize = 0.;
	float64 modelSkipX = 0.;
	float64 modelSkipY = 0.;
	float64 modelOffset = 0.;
	float64 symbolSize = 0.;
	float64 symbolSkipX = 0.;
	float64 symbolSkipY = 0.;
	float64 symbolJitterX = 0.;
	float64 symbolJitterY = 0.;

	[[nodiscard]] static PeerQrGiftMetrics Live();
};

struct PeerQrGiftRest {
	QImage model;
	QImage symbol;
	PeerQrGiftMetrics metrics;
};

void PaintPeerQrGiftRest(
	QPainter &p,
	const PeerQrLayerFalloff &falloff,
	QPointF origin,
	QRectF card,
	const PeerQrGiftRest &rest);

class PeerQrGiftField final {
public:
	PeerQrGiftField(
		PeerQrGiftSource source,
		PeerQrGiftLook look,
		Fn<void()> repaint,
		bool instant);
	~PeerQrGiftField();

	[[nodiscard]] const PeerQrGiftLook &look() const;
	void setSource(PeerQrGiftSource source);
	void startEntry(crl::time now);
	void paint(QPainter &p, const PeerQrEmojiPaint &args);

	[[nodiscard]] bool animating(crl::time now) const;
	[[nodiscard]] PeerQrGiftRest prepareRest(PeerQrGiftMetrics metrics) const;

private:
	void createArt();
	void validateSymbol(crl::time now);

	PeerQrGiftSource _source;
	const PeerQrGiftLook _look;
	const Fn<void()> _repaint;
	std::unique_ptr<Text::CustomEmoji> _model;
	std::unique_ptr<Text::CustomEmoji> _pattern;
	QImage _symbol;
	std::optional<crl::time> _entryAt;
	crl::time _modelReadyAt = 0;
	crl::time _symbolReadyAt = 0;

};

} // namespace Ui

namespace gift_field {
using namespace Ui;
namespace {

constexpr auto kModelScaleMin = 0.93;
constexpr auto kModelScaleMax = 1.07;
constexpr auto kModelTilt = 11.;
constexpr auto kSymbolScaleMin = 0.75;
constexpr auto kSymbolScaleRange = 0.5;
constexpr auto kSymbolEmptyShare = 0.39;
constexpr auto kSymbolAlpha = 0.37;
constexpr auto kClearance = 0.8;
constexpr auto kModelPopDuration = crl::time(315);
constexpr auto kModelStagger = crl::time(200);
constexpr auto kSymbolFadeDuration = crl::time(300);
constexpr auto kSymbolStagger = crl::time(300);
constexpr auto kEntryDuration = std::max(
	kSymbolStagger + kSymbolFadeDuration,
	kModelStagger + kModelPopDuration);

enum class Salt : uint32 {
	ModelRadius = 101,
	ModelAngle,
	ModelScale,
	ModelTilt,
	ModelDelay,
	SymbolEmpty,
	SymbolX,
	SymbolY,
	SymbolHeight,
	SymbolDelay,
};

struct Item {
	QPointF center;
	float64 size = 0.;
	float64 rotation = 0.;
	float64 delay = 0.;
};

[[nodiscard]] float64 NodeRandom(int row, int column, Salt salt) {
	return PeerQrNodeHash(row, column, uint32(salt)) / 4294967296.;
}

[[nodiscard]] std::pair<QPointF, float64> ModelFlat(
		int row,
		int column,
		QPointF origin,
		const PeerQrGiftMetrics &metrics) {
	const auto random = [&](Salt salt) {
		return NodeRandom(row, column, salt);
	};
	const auto shift = (row & 1) ? 0.5 : 0.;
	const auto radius = metrics.modelOffset * random(Salt::ModelRadius);
	const auto angle = 2. * M_PI * random(Salt::ModelAngle);
	const auto flat = origin + QPointF(
		(column + shift) * metrics.modelSkipX + radius * std::cos(angle),
		row * metrics.modelSkipY + radius * std::sin(angle));
	const auto size = metrics.modelSize * (kModelScaleMin
		+ (kModelScaleMax - kModelScaleMin) * random(Salt::ModelScale));
	return { flat, size };
}

[[nodiscard]] bool NearModel(
		QPointF flat,
		float64 size,
		QPointF origin,
		const PeerQrGiftMetrics &metrics) {
	const auto relative = flat - origin;
	const auto rowNear = int(std::round(relative.y() / metrics.modelSkipY));
	for (auto row = rowNear - 1; row <= rowNear + 1; ++row) {
		const auto shift = (row & 1) ? 0.5 : 0.;
		const auto columnNear = int(std::round(
			relative.x() / metrics.modelSkipX - shift));
		for (auto column = columnNear - 1; column <= columnNear + 1; ++column) {
			const auto [model, modelSize] = ModelFlat(
				row,
				column,
				origin,
				metrics);
			const auto delta = flat - model;
			const auto clearance = kClearance * (modelSize + size) / 2.;
			if (QPointF::dotProduct(delta, delta) < clearance * clearance) {
				return true;
			}
		}
	}
	return false;
}

template <typename Callback>
void EnumerateModels(
		const PeerQrLayerFalloff &falloff,
		QPointF origin,
		const PeerQrGiftMetrics &metrics,
		Callback &&callback) {
	if (metrics.modelSkipX <= 0. || metrics.modelSkipY <= 0.) {
		return;
	}
	const auto reach = falloff.reach(metrics.modelOffset
		+ metrics.modelSize * kModelScaleMax / M_SQRT2);
	const auto rowFrom = int(std::ceil(
		(reach.top() - origin.y()) / metrics.modelSkipY));
	const auto rowTill = int(std::floor(
		(reach.bottom() - origin.y()) / metrics.modelSkipY));
	for (auto row = rowFrom; row <= rowTill; ++row) {
		const auto shift = (row & 1) ? 0.5 : 0.;
		const auto columnFrom = int(std::ceil(
			(reach.left() - origin.x()) / metrics.modelSkipX - shift));
		const auto columnTill = int(std::floor(
			(reach.right() - origin.x()) / metrics.modelSkipX - shift));
		for (auto column = columnFrom; column <= columnTill; ++column) {
			const auto [flat, size] = ModelFlat(row, column, origin, metrics);
			const auto place = PeerQrPlaceItem(falloff, flat, size);
			if (!place) {
				continue;
			}
			const auto random = [&](Salt salt) {
				return NodeRandom(row, column, salt);
			};
			callback(Item{
				.center = place->position,
				.size = size * place->scale,
				.rotation = kModelTilt * (2. * random(Salt::ModelTilt) - 1.),
				.delay = random(Salt::ModelDelay),
			});
		}
	}
}

template <typename Callback>
void EnumerateSymbols(
		const PeerQrLayerFalloff &falloff,
		QPointF origin,
		const PeerQrGiftMetrics &metrics,
		Callback &&callback) {
	if (metrics.symbolSkipX <= 0.
		|| metrics.symbolSkipY <= 0.
		|| metrics.modelSkipX <= 0.
		|| metrics.modelSkipY <= 0.) {
		return;
	}
	const auto reach = falloff.reach(
		std::max(metrics.symbolJitterX, metrics.symbolJitterY)
		+ metrics.symbolSize * (kSymbolScaleMin + kSymbolScaleRange) / 2.);
	const auto rowFrom = int(std::ceil(
		(reach.top() - origin.y()) / metrics.symbolSkipY));
	const auto rowTill = int(std::floor(
		(reach.bottom() - origin.y()) / metrics.symbolSkipY));
	for (auto row = rowFrom; row <= rowTill; ++row) {
		const auto shift = (row & 1) ? 0.5 : 0.;
		const auto columnFrom = int(std::ceil(
			(reach.left() - origin.x()) / metrics.symbolSkipX - shift));
		const auto columnTill = int(std::floor(
			(reach.right() - origin.x()) / metrics.symbolSkipX - shift));
		for (auto column = columnFrom; column <= columnTill; ++column) {
			const auto random = [&](Salt salt) {
				return NodeRandom(row, column, salt);
			};
			if (random(Salt::SymbolEmpty) < kSymbolEmptyShare) {
				continue;
			}
			const auto jitter = QPointF(
				metrics.symbolJitterX * (2. * random(Salt::SymbolX) - 1.),
				metrics.symbolJitterY * (2. * random(Salt::SymbolY) - 1.));
			const auto flat = origin + jitter + QPointF(
				(column + shift) * metrics.symbolSkipX,
				row * metrics.symbolSkipY);
			const auto height = random(Salt::SymbolHeight);
			const auto size = metrics.symbolSize
				* (kSymbolScaleMin + kSymbolScaleRange * height * height);
			const auto place = PeerQrPlaceItem(falloff, flat, size);
			if (!place || NearModel(flat, size, origin, metrics)) {
				continue;
			}
			callback(Item{
				.center = place->position,
				.size = size * place->scale,
				.delay = random(Salt::SymbolDelay),
			});
		}
	}
}

[[nodiscard]] QRectF ItemRect(const Item &item) {
	const auto half = item.size / 2.;
	return QRectF(
		item.center - QPointF(half, half),
		QSizeF(item.size, item.size));
}

[[nodiscard]] float64 EntryProgress(
		crl::time now,
		crl::time start,
		crl::time duration) {
	return std::clamp(float64(now - start) / duration, 0., 1.);
}

} // namespace

PeerQrGiftMetrics PeerQrGiftMetrics::Live() {
	return {
		.modelSize = float64(st::peerQrGiftModelSize),
		.modelSkipX = float64(st::peerQrGiftModelSkipX),
		.modelSkipY = float64(st::peerQrGiftModelSkipY),
		.modelOffset = float64(st::peerQrGiftModelOffset),
		.symbolSize = float64(st::peerQrGiftSymbolSize),
		.symbolSkipX = float64(st::peerQrGiftSymbolSkipX),
		.symbolSkipY = float64(st::peerQrGiftSymbolSkipY),
		.symbolJitterX = float64(st::peerQrGiftSymbolJitterX),
		.symbolJitterY = float64(st::peerQrGiftSymbolJitterY),
	};
}

void PaintPeerQrGiftRest(
		QPainter &p,
		const PeerQrLayerFalloff &falloff,
		QPointF origin,
		QRectF card,
		const PeerQrGiftRest &rest) {
	if (rest.model.isNull() && rest.symbol.isNull()) {
		return;
	}
	const auto cull = PeerQrCardCull(card);
	p.save();
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	if (!rest.symbol.isNull()) {
		p.setOpacity(kSymbolAlpha);
		EnumerateSymbols(falloff, origin, rest.metrics, [&](const Item &item) {
			if (!PeerQrCovered(cull, item.center, item.size)) {
				p.drawImage(ItemRect(item), rest.symbol);
			}
		});
		p.setOpacity(1.);
	}
	if (!rest.model.isNull()) {
		const auto base = p.transform();
		const auto frame = QRectF(QPointF(), QSizeF(rest.model.size()));
		EnumerateModels(falloff, origin, rest.metrics, [&](const Item &item) {
			if (!PeerQrCovered(cull, item.center, item.size)) {
				PeerQrApplyItemTransform(
					p,
					base,
					item.center,
					item.rotation,
					item.size,
					frame.width());
				p.drawImage(frame, rest.model);
			}
		});
	}
	p.restore();
}

PeerQrGiftField::PeerQrGiftField(
	PeerQrGiftSource source,
	PeerQrGiftLook look,
	Fn<void()> repaint,
	bool instant)
: _source(std::move(source))
, _look(std::move(look))
, _repaint(std::move(repaint)) {
	if (instant) {
		const auto settled = crl::now() - kSymbolStagger - kSymbolFadeDuration;
		_entryAt = settled;
		createArt();
		validateSymbol(settled);
		if (_model && _model->ready()) {
			_modelReadyAt = settled;
		}
	}
}

PeerQrGiftField::~PeerQrGiftField() = default;

const PeerQrGiftLook &PeerQrGiftField::look() const {
	return _look;
}

void PeerQrGiftField::setSource(PeerQrGiftSource source) {
	if (_source.patternFrame != source.patternFrame) {
		_symbol = QImage();
	}
	_source = std::move(source);
	if (_repaint) {
		_repaint();
	}
}

void PeerQrGiftField::startEntry(crl::time now) {
	if (!_entryAt) {
		_entryAt = now;
	}
}

void PeerQrGiftField::paint(QPainter &p, const PeerQrEmojiPaint &args) {
	const auto now = args.now;
	createArt();
	validateSymbol(now);
	if (_model && !_modelReadyAt && _model->ready()) {
		_modelReadyAt = now;
	}
	if (!_entryAt) {
		return;
	}
	const auto metrics = PeerQrGiftMetrics::Live();
	const auto entryAt = *_entryAt;
	const auto instant = anim::Disabled();
	const auto cull = PeerQrCardCull(args.card);
	p.save();
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	if (!_symbol.isNull()) {
		const auto start = std::max(entryAt, _symbolReadyAt);
		const auto paintSymbol = [&](const Item &item) {
			const auto fade = instant ? 1. : anim::easeOutCubic(
				1.,
				EntryProgress(
					now,
					start + crl::time(kSymbolStagger * item.delay),
					kSymbolFadeDuration));
			if (fade <= 0. || PeerQrCovered(cull, item.center, item.size)) {
				return;
			}
			p.setOpacity(kSymbolAlpha * fade);
			p.drawImage(ItemRect(item), _symbol);
		};
		EnumerateSymbols(args.falloff, args.origin, metrics, paintSymbol);
		p.setOpacity(1.);
	}
	const auto frame = _modelReadyAt ? float64(_model->width()) : 0.;
	if (frame > 0.) {
		const auto start = std::max(entryAt, _modelReadyAt);
		const auto base = p.transform();
		const auto paintModel = [&](const Item &item) {
			const auto scale = instant ? 1. : anim::easeOutBack(
				1.,
				EntryProgress(
					now,
					start + crl::time(kModelStagger * item.delay),
					kModelPopDuration));
			const auto size = item.size * scale;
			if (size <= 0. || PeerQrCovered(cull, item.center, size)) {
				return;
			}
			PeerQrApplyItemTransform(
				p,
				base,
				item.center,
				item.rotation,
				size,
				frame);
			_model->paint(p, {
				.textColor = QColor(255, 255, 255),
				.now = now,
				.paused = args.paused,
			});
		};
		EnumerateModels(args.falloff, args.origin, metrics, paintModel);
	}
	p.restore();
}

bool PeerQrGiftField::animating(crl::time now) const {
	if (anim::Disabled()) {
		return false;
	} else if (!_entryAt) {
		return true;
	}
	const auto entryAt = *_entryAt;
	const auto entering = [&](crl::time readyAt) {
		return readyAt && (now < std::max(entryAt, readyAt) + kEntryDuration);
	};
	return entering(_modelReadyAt) || entering(_symbolReadyAt);
}

PeerQrGiftRest PeerQrGiftField::prepareRest(PeerQrGiftMetrics metrics) const {
	const auto frame = (_model && _model->ready()) ? _model->width() : 0;
	return {
		.model = ((frame > 0)
			? PeerQrRenderStill(_model.get(), frame, QColor(255, 255, 255))
			: QImage()),
		.symbol = _symbol,
		.metrics = metrics,
	};
}

void PeerQrGiftField::createArt() {
	if (!_model && _source.model && !_look.model.isEmpty()) {
		_model = _source.model(_look.model, _repaint);
	}
	if (!_pattern && _source.pattern && !_look.pattern.isEmpty()) {
		_pattern = _source.pattern(_look.pattern, _repaint);
	}
}

void PeerQrGiftField::validateSymbol(crl::time now) {
	if (!_symbol.isNull()
		|| !_pattern
		|| _source.patternFrame <= 0
		|| !_pattern->ready()) {
		return;
	}
	_symbol = PeerQrRenderStill(
		_pattern.get(),
		_source.patternFrame,
		_look.patternColor);
	if (!_symbolReadyAt) {
		_symbolReadyAt = now;
	}
}

} // namespace Ui

namespace Ui {using gift_field::PeerQrGiftLook;
using gift_field::PeerQrGiftArtFactory;
using gift_field::PeerQrGiftSource;
using gift_field::PeerQrGiftMetrics;
using gift_field::PeerQrGiftRest;
using gift_field::PaintPeerQrGiftRest;
using gift_field::PeerQrGiftField;}

} // namespace qr_field_port

namespace Ui {
struct PeerQrAppearance {QColor edge,center;std::vector<QString> emoji;qr_field_port::Ui::PeerQrGiftLook gift;bool operator==(const PeerQrAppearance&)const=default;};
struct PeerQrColors {QColor ink,foreground,control,glass;bool operator==(const PeerQrColors&)const=default;};
using namespace qr_field_port::Ui;
struct PeerQrImageArgs {
	PeerQrAppearance appearance;
	PeerQrColors colors;
	QString link;
	QFont usernameFont;
	QStringList usernameLines;
	int cardWidth = 0;
	int margin = 0;
	int shadowRadius = 0;
	int shadowShift = 0;
	PeerQrEmojiRest emoji;
	PeerQrGiftRest gift;
	QPointF layerOffset;
	float64 layerBand = 0.;
};

namespace {
constexpr auto kCardHeightRatio = 1.07;
constexpr auto kCardRadiusRatio = 0.125;
constexpr auto kQrSideRatio = 0.70;
constexpr auto kQrTopRatio = 0.12;
constexpr auto kLogoRatio = 0.175;
constexpr auto kInkContrast = 4.4;
constexpr auto kForegroundContrast = 4.5;
constexpr auto kInkChromaScale = 1.25;
constexpr auto kInkChromaAdd = 0.02;
constexpr auto kInkChromaMax = 0.20;
constexpr auto kDarkInkGlassAlpha = 0.35;
constexpr auto kWhiteGlyphGlassAlpha = 0.12;
constexpr auto kWhiteGlyphContrast = 3.;
constexpr auto kGlassAlpha = 0.25;
constexpr auto kGradientRadiusToCard = 1.6;
constexpr auto kGradientSteps = 8;
constexpr auto kGradientMiddleMix = 0.5;
constexpr auto kDarkEdgeFrom = 7.;
constexpr auto kDarkEdgeTill = 11.;
constexpr auto kDarkInkContrast = 2.3;
constexpr auto kShadowAlpha = 0.13;
constexpr auto kImageScale = 4;
constexpr auto kQrOversample = 2;
constexpr auto kSolveIterations = 24;
constexpr auto kPlaneCenterX = 0.46;
constexpr auto kPlaneCenterY = 0.525;
constexpr auto kBloomDuration = crl::time(800);
constexpr auto kBloomSpread = 0.6;
constexpr auto kFlyInDuration = crl::time(500);
constexpr auto kLoopPeriod = crl::time(900);
constexpr auto kPlaneMinWidth = 0.44;
constexpr auto kPlaneAxisAngle = 35.;
constexpr auto kPlaneAxisX = 0.452;
constexpr auto kPlaneAxisY = 0.394;
constexpr auto kPlaneTurn = 8.6;
constexpr auto kFlyInOffset = 0.55;
constexpr auto kFlyInScale = 0.5;
constexpr auto kStreakAlpha = 0.18;
constexpr auto kStreakLength = 0.45;
constexpr auto kStreakWidth = 0.05;
constexpr auto kStreakTravel = 2.5;
constexpr auto kStreakSourceAngle = 39.;
constexpr auto kStreakSourceDistance = 2.5;
constexpr auto kStreakLanes = std::array{ -0.78, -0.58, 0.66, -0.38, 0.80 };
constexpr auto kSwapDelay = crl::time(40);
constexpr auto kSwapDuration = crl::time(450);
constexpr auto kSwapTravel = crl::time(350);
constexpr auto kDustLife = crl::time(100);
constexpr auto kDustPerModule = 3;
constexpr auto kDustSizeMin = 0.35;
constexpr auto kDustSizeMax = 0.7;
constexpr auto kDustRiseMin = 0.6;
constexpr auto kDustRiseMax = 1.2;
constexpr auto kDustDrift = 0.5;
constexpr auto kBounceDuration = crl::time(320);
constexpr auto kBouncePeak = 1.03;
constexpr auto kBounceTrough = 0.995;
constexpr auto kBouncePeakAt = 0.25;
constexpr auto kBounceTroughAt = 0.6;
constexpr auto kWaveDuration = crl::time(600);
constexpr auto kWavePower = 2.4;
constexpr auto kWaveGlowAlpha = 0.38;
constexpr auto kWaveTintMix = 0.55;
// Qt's flattened circle strays from the true one by less than this
constexpr auto kCircleSlack = 1.;
constexpr auto kCircleSlackPerRadius = 0.001;
constexpr auto kDipDuration = crl::time(360);
constexpr auto kDipDepth = 0.03;
constexpr auto kFinderSize = 7;

struct CardLayout {
	QSize size;
	QRect qr;
	QRect logo;
	QRect band;
	int radius = 0;
};

struct UsernameFit {
	QFont font;
	QStringList lines;
};

struct CardContent {
	QImage shadow;
	QImage qr;
	Qr::Data data;
	QImage plane;
	UsernameFit username;
	QColor ink;
	QPoint shadowPosition;
};

struct QrSwap {
	QImage qr;
	Qr::Data data;
	crl::time startedAt = 0;
};

struct PlaneState {
	QPointF shift;
	float64 scale = 1.;
	float64 width = 1.;
	float64 rotation = 0.;
	float64 opacity = 1.;
	float64 streaks = 0.;
	float64 travel = 0.;
};

struct CardFrame {
	PlaneState plane;
	float64 bloom = 1.;
	const QrSwap *swap = nullptr;
	crl::time swapElapsed = 0;
};

struct BackgroundRequest {
	QSize size;
	QColor center;
	QColor edge;
	QPointF gradientCenter;
	float64 gradientRadius = 0.;
};

[[nodiscard]] QColor SolveLightness(
		float64 hue,
		float64 chroma,
		const QColor &against,
		float64 contrast) {
	auto from = 0.;
	auto till = ToLab(against).lightness;
	for (auto i = 0; i != kSolveIterations; ++i) {
		const auto middle = (from + till) / 2.;
		const auto color = FromLch(middle, chroma, hue);
		if (CountContrast(color, against) >= contrast) {
			from = middle;
		} else {
			till = middle;
		}
	}
	return FromLch(from, chroma, hue);
}

[[nodiscard]] QColor MixLab(
		const QColor &a,
		const QColor &b,
		float64 ratio) {
	const auto mix = [&](float64 from, float64 till) {
		return from + (till - from) * ratio;
	};
	const auto from = ToLab(a);
	const auto till = ToLab(b);
	const auto lab = Lab{
		.lightness = mix(from.lightness, till.lightness),
		.a = mix(from.a, till.a),
		.b = mix(from.b, till.b),
	};
	auto result = FromLch(lab.lightness, Chroma(lab), Hue(lab));
	result.setAlphaF(mix(a.alphaF(), b.alphaF()));
	return result;
}

[[nodiscard]] PeerQrColors MixColors(
		const PeerQrColors &a,
		const PeerQrColors &b,
		float64 ratio) {
	return {
		.ink = MixLab(a.ink, b.ink, ratio),
		.foreground = MixLab(a.foreground, b.foreground, ratio),
		.control = MixLab(a.control, b.control, ratio),
		.glass = MixLab(a.glass, b.glass, ratio),
	};
}

[[nodiscard]] QColor ComputeWaveTint(const PeerQrAppearance &appearance) {
	const auto center = appearance.center.isValid()
		? appearance.center
		: appearance.edge;
	return MixLab(center, QColor(255, 255, 255), kWaveTintMix);
}

[[nodiscard]] float64 InkChroma(float64 chroma) {
	return std::min(chroma * kInkChromaScale + kInkChromaAdd, kInkChromaMax);
}

[[nodiscard]] QColor BackdropInk(const PeerQrAppearance &appearance) {
	const auto white = QColor(255, 255, 255);
	const auto edge = ToLab(appearance.edge);
	const auto hue = Hue(edge);
	const auto shipped = SolveLightness(
		hue,
		InkChroma(Chroma(edge)),
		white,
		kInkContrast);
	const auto darkness = std::clamp(
		(CountContrast(appearance.edge, white) - kDarkEdgeFrom)
			/ (kDarkEdgeTill - kDarkEdgeFrom),
		0.,
		1.);
	if (darkness <= 0.) {
		return shipped;
	}
	// The recorded dark neutrals' ink is that much darker than their centre.
	const auto shade = SolveLightness(
		hue,
		Chroma(edge),
		appearance.center,
		kDarkInkContrast);
	if (CountContrast(shade, white) <= CountContrast(shipped, white)) {
		return shipped;
	}
	return (darkness >= 1.) ? shade : MixLab(shipped, shade, darkness);
}

[[nodiscard]] PeerQrColors ComputePeerQrColors(
		const PeerQrAppearance &appearance) {
	const auto white = QColor(255, 255, 255);
	const auto edge = ToLab(appearance.edge);
	const auto hue = Hue(edge);
	const auto chroma = InkChroma(Chroma(edge));
	const auto reference = MixLab(
		appearance.center,
		appearance.edge,
		kGradientMiddleMix);
	const auto stops = std::vector{
		appearance.center,
		reference,
		appearance.edge,
	};
	const auto darkness = [&](const QColor &color) {
		return CountContrast(color, white);
	};
	const auto darkest = *ranges::max_element(
		stops,
		ranges::less(),
		darkness);
	const auto dark = SolveLightness(
		hue,
		chroma,
		darkest,
		kForegroundContrast);
	const auto glass = [&](float64 alpha) {
		return anim::color(reference, white, alpha);
	};
	const auto whiteContrast = CountContrast(
		white,
		glass(kWhiteGlyphGlassAlpha));
	const auto whiteGlyphs = (whiteContrast >= kWhiteGlyphContrast)
		|| (whiteContrast >= CountContrast(dark, glass(kDarkInkGlassAlpha)));
	return {
		.ink = BackdropInk(appearance),
		.foreground = whiteGlyphs ? white : dark,
		.control = anim::with_alpha(
			white,
			whiteGlyphs ? kWhiteGlyphGlassAlpha : kDarkInkGlassAlpha),
		.glass = anim::with_alpha(white, kGlassAlpha),
	};
}

[[nodiscard]] bool SameBackdrop(PeerQrAppearance a, PeerQrAppearance b) {
	a.emoji.clear();
	b.emoji.clear();
	return a == b;
}

[[nodiscard]] float64 DipScale(crl::time startedAt, crl::time now) {
	const auto progress = float64(now - startedAt) / kDipDuration;
	return (!startedAt || progress <= 0. || progress >= 1.)
		? 1.
		: (1. - kDipDepth * std::sin(M_PI * progress));
}

[[nodiscard]] CardLayout ComputeCardLayout(int width, bool withUsername) {
	const auto part = [&](float64 ratio) {
		return int(base::SafeRound(width * ratio));
	};
	const auto height = withUsername ? part(kCardHeightRatio) : width;
	const auto side = part(kQrSideRatio);
	const auto left = (width - side) / 2;
	const auto qr = QRect(
		left,
		withUsername ? part(kQrTopRatio) : left,
		side,
		side);
	const auto logo = int(base::SafeRound(side * kLogoRatio));
	const auto bottom = qr.y() + qr.height();
	return {
		.size = QSize(width, height),
		.qr = qr,
		.logo = QRect(
			qr.x() + (side - logo) / 2,
			qr.y() + (side - logo) / 2,
			logo,
			logo),
		.band = QRect(0, bottom, width, height - bottom),
		.radius = part(kCardRadiusRatio),
	};
}

[[nodiscard]] QStringList SplitInTwoLines(
		const QString &text,
		const QFontMetricsF &metrics) {
	auto best = 1;
	auto bestWidth = std::numeric_limits<float64>::max();
	for (auto i = 1; i < text.size(); ++i) {
		const auto wider = std::max(
			metrics.horizontalAdvance(text.left(i)),
			metrics.horizontalAdvance(text.mid(i)));
		if (wider < bestWidth) {
			best = i;
			bestWidth = wider;
		}
	}
	return { text.left(best), text.mid(best) };
}

[[nodiscard]] bool LinesFit(
		const QStringList &lines,
		const QFontMetricsF &metrics,
		int available,
		int bandHeight) {
	return (lines.size() * metrics.height() <= bandHeight)
		&& ranges::all_of(lines, [&](const QString &line) {
			return metrics.horizontalAdvance(line) <= available;
		});
}

[[nodiscard]] UsernameFit FitUsername(
		const QString &text,
		int available,
		int bandHeight,
		const std::array<QFont, 3> &steps,
		int floorPixelSize) {
	if (text.isEmpty()) {
		return {};
	}
	const auto single = QStringList{ text };
	const auto fitsLine = [&](const QFont &font) {
		return LinesFit(single, QFontMetricsF(font), available, bandHeight);
	};
	for (const auto &font : steps) {
		if (fitsLine(font)) {
			return { .font = font, .lines = single };
		}
	}
	auto font = steps.back();
	const auto small = font.pixelSize();
	for (auto size = small - 1; size >= floorPixelSize; --size) {
		font.setPixelSize(size);
		if (fitsLine(font)) {
			return { .font = font, .lines = single };
		}
	}
	for (auto size = small; ; --size) {
		font.setPixelSize(size);
		const auto metrics = QFontMetricsF(font);
		auto lines = SplitInTwoLines(text, metrics);
		const auto fits = LinesFit(lines, metrics, available, bandHeight);
		if (fits || size <= floorPixelSize) {
			return { .font = font, .lines = std::move(lines) };
		}
	}
}

// Explicit binding to the independently checked production lib_qr image API.
[[nodiscard]] QImage PrepareQrImage(const Qr::Data& data,int side,const QColor& ink,int ratio){return data.size>0?::desktop_assets::native_peer_qr_image(data.payload,side,ink,ratio):QImage();}

[[nodiscard]] QImage PrepareCardShadow(
		QSize size,
		int radius,
		int blur,
		float64 alpha,
		int ratio) {
	auto mask = QImage(
		(size + QSize(2 * blur, 2 * blur)) * ratio,
		QImage::Format_RGB32);
	mask.fill(Qt::black);
	mask.setDevicePixelRatio(ratio);
	{
		auto p = QPainter(&mask);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(Qt::white);
		p.drawRoundedRect(QRect(QPoint(blur, blur), size), radius, radius);
	}
	return style::colorizeImage(
		Images::BlurLargeImage(std::move(mask), blur * ratio),
		anim::with_alpha(QColor(0, 0, 0), alpha));
}

[[nodiscard]] QImage PreparePlane(int side, int ratio) {
	auto result = QImage(
		QSize(side, side) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		auto hq = PainterHighQualityEnabler(p);
		auto svg = QSvgRenderer(u":/native/icons/plane_white.svg"_q);
		svg.render(&p, QRectF(QPointF(), QSizeF(result.size())));
	}
	result.setDevicePixelRatio(ratio);
	return result;
}

[[nodiscard]] CardContent PrepareCardContent(
		const CardLayout &layout,
		const QString &link,
		const QColor &ink,
		int shadowRadius,
		int shadowShift,
		int ratio) {
	auto data = link.isEmpty() ? Qr::Data() : Qr::Encode(link);
	auto qr = PrepareQrImage(data, layout.qr.width(), ink, ratio);
	return {
		.shadow = PrepareCardShadow(
			layout.size,
			layout.radius,
			shadowRadius,
			kShadowAlpha,
			ratio),
		.qr = std::move(qr),
		.data = std::move(data),
		.plane = PreparePlane(layout.logo.width(), ratio),
		.ink = ink,
		.shadowPosition = QPoint(-shadowRadius, shadowShift - shadowRadius),
	};
}

void PaintAppearanceGradient(
		QPainter &p,
		const QRect &rect,
		QPointF center,
		float64 radius,
		const QColor &centerColor,
		const QColor &edgeColor) {
	auto stops = QGradientStops();
	stops.reserve(kGradientSteps + 1);
	for (auto i = 0; i <= kGradientSteps; ++i) {
		const auto ratio = float64(i) / kGradientSteps;
		stops.push_back({ ratio, MixLab(centerColor, edgeColor, ratio) });
	}
	auto gradient = QRadialGradient(center, radius);
	gradient.setStops(stops);
	p.fillRect(rect, gradient);
}

[[nodiscard]] QImage ComposeColorBackground(
		const BackgroundRequest &request) {
	auto result = QImage(request.size, QImage::Format_ARGB32_Premultiplied);
	auto p = QPainter(&result);
	const auto rect = QRect(QPoint(), request.size);
	PaintAppearanceGradient(
		p,
		rect,
		request.gradientCenter,
		request.gradientRadius,
		request.center,
		request.edge);
	p.end();
	return result;
}

[[nodiscard]] QImage ComposeBackground(const BackgroundRequest &request) {
	if (request.size.isEmpty() || !request.center.isValid()) {
		return QImage();
	}
	return ComposeColorBackground(request);
}

[[nodiscard]] float64 FarthestCorner(QPointF center, QSizeF size) {
	return std::hypot(
		std::max(center.x(), size.width() - center.x()),
		std::max(center.y(), size.height() - center.y()));
}

[[nodiscard]] float64 WaveRadius(float64 farthest, float64 progress) {
	return (farthest + st::peerQrWaveOvershoot)
		* (1. - std::pow(1. - progress, kWavePower));
}

enum class WaveSide {
	Outside,
	Inside,
	Edge,
};

[[nodiscard]] WaveSide CircleSide(
		QPointF center,
		float64 radius,
		const std::vector<QRect> &parts) {
	const auto slack = kCircleSlack + radius * kCircleSlackPerRadius;
	auto inside = true;
	auto outside = true;
	for (const auto &part : parts) {
		const auto box = QRectF(part);
		const auto nearest = std::hypot(
			std::max({ box.left() - center.x(), 0., center.x() - box.right() }),
			std::max({ box.top() - center.y(), 0., center.y() - box.bottom() }));
		const auto farthest = std::hypot(
			std::max(
				std::abs(box.left() - center.x()),
				std::abs(box.right() - center.x())),
			std::max(
				std::abs(box.top() - center.y()),
				std::abs(box.bottom() - center.y())));
		inside = inside && (farthest <= radius - slack);
		outside = outside && (nearest >= radius + slack);
	}
	return inside
		? WaveSide::Inside
		: outside
		? WaveSide::Outside
		: WaveSide::Edge;
}

[[nodiscard]] bool MeetsCorner(const QRect &box, const QRect &area) {
	const auto radius = st::boxRadius;
	return !box.marginsRemoved({ radius, 0, radius, 0 }).contains(area)
		&& !box.marginsRemoved({ 0, radius, 0, radius }).contains(area);
}

void PaintWaveGlow(
		QPainter &p,
		const QRect &rect,
		const QRect &area,
		QPointF center,
		float64 radius,
		float64 progress,
		const QColor &tint) {
	const auto alpha = kWaveGlowAlpha * (1. - progress);
	const auto half = (st::peerQrWaveGlowFrom
		+ (st::peerQrWaveGlowTill - st::peerQrWaveGlowFrom) * progress) / 2.;
	if (radius <= 0. || alpha <= 0. || half <= 0.) {
		return;
	}
	const auto outer = radius + half;
	auto transparent = tint;
	transparent.setAlpha(0);
	auto peak = tint;
	peak.setAlphaF(alpha);
	auto stops = QGradientStops();
	if (radius > half) {
		stops.push_back({ (radius - half) / outer, transparent });
	} else {
		auto inner = tint;
		inner.setAlphaF(alpha * (1. - radius / half));
		stops.push_back({ 0., inner });
	}
	stops.push_back({ radius / outer, peak });
	stops.push_back({ 1., transparent });
	auto gradient = QRadialGradient(center, outer);
	gradient.setStops(stops);
	const auto bounds = QRectF(
		center - QPointF(outer, outer),
		QSizeF(2. * outer, 2. * outer));
	const auto fill = bounds.intersected(QRectF(area));
	auto hq = PainterHighQualityEnabler(p);
	if (!MeetsCorner(rect, area)) {
		p.fillRect(fill, gradient);
		return;
	}
	auto rounded = QPainterPath();
	rounded.addRoundedRect(QRectF(rect), st::boxRadius, st::boxRadius);
	p.save();
	p.setClipPath(rounded, Qt::IntersectClip);
	p.fillRect(fill, gradient);
	p.restore();
}

void ClipOutside(
		QPainter &p,
		const QRectF &area,
		const QPainterPath &shapes) {
	if (shapes.isEmpty()) {
		return;
	}
	auto outside = QPainterPath();
	outside.setFillRule(Qt::OddEvenFill);
	outside.addRect(area);
	outside.addPath(shapes);
	p.setClipPath(outside, Qt::IntersectClip);
}

[[nodiscard]] PlaneState ComputePlaneState(
		crl::time elapsed,
		float64 radius) {
	const auto travel = float64(elapsed % kLoopPeriod) / kLoopPeriod;
	if (elapsed < kFlyInDuration) {
		const auto progress = float64(elapsed) / kFlyInDuration;
		const auto eased = anim::easeOutCubic(1., progress);
		const auto offset = kFlyInOffset * radius * (1. - eased) / M_SQRT2;
		return {
			.shift = QPointF(-offset, offset),
			.scale = kFlyInScale + (1. - kFlyInScale) * eased,
			.opacity = std::min(2. * progress, 1.),
			.streaks = progress,
			.travel = travel,
		};
	}
	const auto phase = float64((elapsed - kFlyInDuration) % kLoopPeriod)
		/ kLoopPeriod;
	const auto roll = (1. - std::cos(2. * M_PI * phase)) / 2.;
	return {
		.width = 1. - (1. - kPlaneMinWidth) * roll,
		.rotation = -kPlaneTurn * roll,
		.streaks = 1.,
		.travel = travel,
	};
}

[[nodiscard]] CardFrame ComputeCardFrame(
		crl::time elapsed,
		float64 radius) {
	return {
		.plane = ComputePlaneState(elapsed, radius),
		.bloom = std::min(float64(elapsed) / kBloomDuration, 1.),
	};
}

void PaintStreaks(QPainter &p, const QRect &logo, const PlaneState &state) {
	const auto radius = logo.width() / 2.;
	const auto center = QRectF(logo).center();
	const auto half = kStreakLength * radius / 2.;
	const auto angle = kStreakSourceAngle * M_PI / 180.;
	const auto distance = kStreakSourceDistance * radius;
	// Lanes share one vanishing point, so no two streaks cross in the circle.
	const auto source = center
		+ QPointF(std::cos(angle), -std::sin(angle)) * distance;
	auto color = QColor(255, 255, 255);
	color.setAlphaF(kStreakAlpha * state.streaks);
	p.setPen(QPen(
		color,
		kStreakWidth * radius,
		Qt::SolidLine,
		Qt::RoundCap));
	const auto count = int(kStreakLanes.size());
	for (auto i = 0; i != count; ++i) {
		const auto lane = angle
			+ std::asin(kStreakLanes[i] / kStreakSourceDistance);
		const auto along = QPointF(std::cos(lane), -std::sin(lane));
		const auto foot = source
			- along * QPointF::dotProduct(source - center, along);
		const auto travel = std::fmod(state.travel + float64(i) / count, 1.);
		const auto middle = foot
			+ along * (kStreakTravel * radius * (0.5 - travel));
		p.drawLine(middle - along * half, middle + along * half);
	}
}

void PaintPlane(
		QPainter &p,
		const QRect &logo,
		const QImage &plane,
		const PlaneState &state) {
	if (state.opacity <= 0.) {
		return;
	}
	const auto center = QPointF(
		logo.x() + logo.width() * kPlaneCenterX,
		logo.y() + logo.height() * kPlaneCenterY);
	const auto anchor = QPointF(
		logo.x() + logo.width() * kPlaneAxisX,
		logo.y() + logo.height() * kPlaneAxisY);
	auto circle = QPainterPath();
	circle.addEllipse(logo);
	p.save();
	p.setClipPath(circle);
	if (state.streaks > 0.) {
		PaintStreaks(p, logo, state);
	}
	p.translate(center + state.shift);
	p.scale(state.scale, state.scale);
	p.translate(anchor - center);
	p.rotate(state.rotation - kPlaneAxisAngle);
	p.scale(1., state.width);
	p.rotate(kPlaneAxisAngle);
	p.translate(-anchor);
	p.setOpacity(state.opacity);
	p.drawImage(logo, plane);
	p.restore();
}

void PaintUsername(
		QPainter &p,
		const QRect &band,
		const UsernameFit &username,
		const QColor &ink) {
	const auto metrics = QFontMetricsF(username.font);
	const auto height = metrics.height();
	const auto lines = int(username.lines.size());
	auto top = band.y() + (band.height() - lines * height) / 2.;
	p.setFont(username.font);
	p.setPen(ink);
	for (const auto &line : username.lines) {
		const auto width = metrics.horizontalAdvance(line);
		const auto left = band.x() + (band.width() - width) / 2.;
		p.drawText(QPointF(left, top + metrics.ascent()), line);
		top += height;
	}
}

void PaintBloom(
		QPainter &p,
		const QRect &qr,
		const CardContent &content,
		float64 bloom) {
	const auto &data = content.data;
	const auto count = data.size;
	const auto cell = qr.width() / float64(count);
	const auto middle = count / 2.;
	const auto corner = std::hypot(middle - 0.5, middle - 0.5);
	const auto blankFrom = (count - Qr::ReplaceSize(data, 1)) / 2;
	const auto blankTill = count - blankFrom;
	const auto blank = [&](int index) {
		return (index >= blankFrom) && (index < blankTill);
	};
	const auto dark = [&](int row, int column) {
		return data.values[row * count + column]
			&& !(blank(row) && blank(column));
	};
	const auto progress = [&](int row, int column) {
		const auto distance = std::hypot(
			column + 0.5 - middle,
			row + 0.5 - middle) / corner;
		return std::clamp(
			(bloom - kBloomSpread * distance) / (1. - kBloomSpread),
			0.,
			1.);
	};
	auto finished = QPainterPath();
	p.setBrush(content.ink);
	for (auto row = 0; row != count; ++row) {
		const auto top = qr.y() + row * cell;
		auto from = -1;
		for (auto column = 0; column <= count; ++column) {
			const auto value = (column < count) ? progress(row, column) : 0.;
			if (value >= 1.) {
				if (from < 0) {
					from = column;
				}
				continue;
			} else if (from >= 0) {
				finished.addRect(QRectF(
					qr.x() + from * cell,
					top,
					(column - from) * cell,
					cell));
				from = -1;
			}
			if (value > 0. && dark(row, column)) {
				const auto radius = cell * anim::easeOutCubic(1., value) / 2.;
				p.drawEllipse(
					QPointF(qr.x() + (column + 0.5) * cell, top + cell / 2.),
					radius,
					radius);
			}
		}
	}
	if (!finished.isEmpty()) {
		p.save();
		p.setClipPath(finished);
		p.drawImage(qr, content.qr);
		p.restore();
	}
}

[[nodiscard]] float64 DustRandom(uint32 &seed) {
	seed = PeerQrHash(seed + 0x9E3779B9U);
	return seed / 4294967296.;
}

void PaintSwap(
		QPainter &p,
		const QRect &qr,
		const CardContent &content,
		const QrSwap &swap,
		crl::time elapsed) {
	if (elapsed < 0) {
		p.drawImage(qr, swap.qr);
		return;
	}
	const auto travel = std::min(float64(elapsed) / kSwapTravel, 1.);
	const auto bottom = qr.y() + qr.height();
	const auto front = bottom - travel * qr.height();
	const auto paintPart = [&](
			const QImage &image,
			float64 from,
			float64 till) {
		if (till > from) {
			p.save();
			p.setClipRect(
				QRectF(qr.x(), from, qr.width(), till - from),
				Qt::IntersectClip);
			p.drawImage(qr, image);
			p.restore();
		}
	};
	paintPart(swap.qr, qr.y(), front);
	paintPart(content.qr, front, bottom);

	const auto &data = swap.data;
	const auto count = data.size;
	if (count <= 0) {
		return;
	}
	const auto cell = qr.width() / float64(count);
	const auto speed = qr.height() / float64(kSwapTravel);
	const auto blankFrom = (count - Qr::ReplaceSize(data, 1)) / 2;
	const auto blankTill = count - blankFrom;
	const auto blank = [&](int index) {
		return (index >= blankFrom) && (index < blankTill);
	};
	const auto leading = [&](int index) {
		return index < kFinderSize;
	};
	const auto trailing = [&](int index) {
		return index >= count - kFinderSize;
	};
	const auto dusty = [&](int row, int column) {
		return data.values[row * count + column]
			&& !(blank(row) && blank(column))
			&& !(leading(row) && (leading(column) || trailing(column)))
			&& !(trailing(row) && leading(column));
	};
	for (auto row = 0; row != count; ++row) {
		const auto release = kSwapTravel * (1. - (row + 0.5) / count);
		const auto age = elapsed - release;
		if (age < 0. || age >= kDustLife) {
			continue;
		}
		const auto progress = age / kDustLife;
		auto color = content.ink;
		color.setAlphaF(color.alphaF() * (1. - progress));
		p.setBrush(color);
		for (auto column = 0; column != count; ++column) {
			if (!dusty(row, column)) {
				continue;
			}
			for (auto k = 0; k != kDustPerModule; ++k) {
				auto seed = (uint32(row) << 16)
					| (uint32(column) << 4)
					| uint32(k);
				const auto x = column + DustRandom(seed);
				const auto y = row + DustRandom(seed);
				const auto size = kDustSizeMin
					+ (kDustSizeMax - kDustSizeMin) * DustRandom(seed);
				const auto rise = kDustRiseMin
					+ (kDustRiseMax - kDustRiseMin) * DustRandom(seed);
				const auto drift = kDustDrift * (2. * DustRandom(seed) - 1.);
				const auto radius = size * cell / 2.;
				p.drawEllipse(
					QPointF(
						qr.x() + (x + drift * progress) * cell,
						qr.y() + y * cell - rise * speed * age),
					radius,
					radius);
			}
		}
	}
}

void PaintCard(
		QPainter &p,
		const CardLayout &layout,
		const CardContent &content,
		const CardFrame &frame,
		bool paintUsername = true) {
	p.drawImage(content.shadowPosition, content.shadow);
	auto hq = PainterHighQualityEnabler(p);
	p.setPen(Qt::NoPen);
	p.setBrush(Qt::white);
	p.drawRoundedRect(
		QRect(QPoint(), layout.size),
		layout.radius,
		layout.radius);
	if (frame.swap || !content.qr.isNull()) {
		if (frame.swap) {
			p.save();
			p.setClipRect(QRect(QPoint(), layout.size));
			PaintSwap(p, layout.qr, content, *frame.swap, frame.swapElapsed);
			p.restore();
		} else if (frame.bloom >= 1.) {
			p.drawImage(layout.qr, content.qr);
		} else {
			PaintBloom(p, layout.qr, content, frame.bloom);
		}
		p.setBrush(content.ink);
		p.drawEllipse(layout.logo);
		PaintPlane(p, layout.logo, content.plane, frame.plane);
	}
	if (paintUsername && !content.username.lines.isEmpty()) {
		PaintUsername(p, layout.band, content.username, content.ink);
	}
}

} // namespace

int PeerQrCardHeight(int cardWidth, bool withUsername) {
	return ComputeCardLayout(cardWidth, withUsername).size.height();
}

float64 PeerQrBounceScale(float64 progress) {
	const auto phase = [&](float64 from, float64 till) {
		return (progress - from) / (till - from);
	};
	if (progress < 0. || progress >= 1.) {
		return 1.;
	} else if (progress <= kBouncePeakAt) {
		const auto rise = anim::easeOutCubic(1., phase(0., kBouncePeakAt));
		return 1. + (kBouncePeak - 1.) * rise;
	} else if (progress <= kBounceTroughAt) {
		const auto fall = anim::sineInOut(
			1.,
			phase(kBouncePeakAt, kBounceTroughAt));
		return kBouncePeak + (kBounceTrough - kBouncePeak) * fall;
	}
	const auto settle = anim::sineInOut(1., phase(kBounceTroughAt, 1.));
	return kBounceTrough + (1. - kBounceTrough) * settle;
}

PeerQrAppearance PeerQrDefaultAppearance() {
	return {
		.edge = QColor(0x0e, 0x0f, 0x0f),
		.center = QColor(0x36, 0x37, 0x38),
	};
}

QImage RenderPeerQrImage(PeerQrImageArgs args) {
	const auto layout = ComputeCardLayout(
		args.cardWidth,
		!args.usernameLines.isEmpty());
	auto content = PrepareCardContent(
		layout,
		args.link,
		args.colors.ink,
		args.shadowRadius,
		args.shadowShift,
		1);
	content.username = UsernameFit{
		.font = std::move(args.usernameFont),
		.lines = std::move(args.usernameLines),
	};
	const auto margin = QSize(2 * args.margin, 2 * args.margin);
	const auto size = layout.size + margin;
	const auto card = QRectF(
		QPointF(args.margin, args.margin),
		QSizeF(layout.size));
	const auto &appearance = args.appearance;
	auto result = ComposeBackground({
		.size = size,
		.center = appearance.center,
		.edge = appearance.edge,
		.gradientCenter = card.center(),
		.gradientRadius = kGradientRadiusToCard * args.cardWidth,
	});
	if (!result.isNull()) {
		const auto falloff = PeerQrLayerFalloff{
			.area = QRectF(QPointF(), QSizeF(size)),
			.band = args.layerBand,
		};
		auto p = QPainter(&result);
		PaintPeerQrEmojiRest(
			p,
			falloff,
			card.center() + args.layerOffset,
			card,
			args.emoji);
		PaintPeerQrGiftRest(
			p,
			falloff,
			card.center() + args.layerOffset,
			card,
			args.gift);
		p.translate(args.margin, args.margin);
		PaintCard(p, layout, content, CardFrame());
	}
	return result;
}

}


} // namespace native_peer_qr_source

int native_peer_qr_device_ratio(qreal ratio){return std::isfinite(ratio)?int(std::ceil(std::clamp(ratio,qreal(1),qreal(3)))):1;}

NativePeerQrColors native_peer_qr_colors(const NativePeerQrAppearance& appearance){
    const auto value=native_peer_qr_source::Ui::ComputePeerQrColors({.edge=appearance.edge,.center=appearance.center});
    return {value.ink,value.foreground,value.control,value.glass};
}

namespace {void nativeQrRequestRest(native_peer_qr_source::Ui::PeerQrImageArgs&,const NativePeerQrImageRequest&);}
QImage native_peer_qr_export_image(const NativePeerQrImageRequest& request){
    using namespace native_peer_qr_source::Ui;
    if(request.link.isEmpty()||request.scale<1||request.scale>4||!request.appearance.edge.isValid()||!request.appearance.center.isValid())return {};
    if(::desktop_assets::native_peer_qr_matrix(request.link).size<=0)return {};
    const int scale=request.scale;const auto label=request.label.toUpper();
    const PeerQrAppearance appearance{.edge=request.appearance.edge,.center=request.appearance.center};
    const auto layout=ComputeCardLayout(288*scale,!label.isEmpty());
    const auto fonts=[](int factor){std::array<QFont,3> result;for(int i=0;i<3;++i){result[i]=QFont("Open Sans");result[i].setPixelSize(std::array{36,30,23}[i]*factor);result[i].setWeight(QFont::DemiBold);const auto style=QFontInfo(result[i]).styleName();if(result[i].bold()&&!style.isEmpty()&&!style.startsWith("Semibold",Qt::CaseInsensitive))result[i].setBold(true);}return result;};
    auto fit=FitUsername(label,252*scale,layout.band.height(),fonts(scale),13*scale);
    if(request.keepScreenLines&&!label.isEmpty()){
        fit=FitUsername(label,252,ComputeCardLayout(288,true).band.height(),fonts(1),13);
        for(int pixels=fit.font.pixelSize()*scale;;--pixels){fit.font.setPixelSize(pixels);if(LinesFit(fit.lines,QFontMetricsF(fit.font),252*scale,layout.band.height())||pixels<=1)break;}
    }
    PeerQrImageArgs args;args.appearance=appearance;args.colors=ComputePeerQrColors(appearance);args.link=request.link;args.usernameFont=fit.font;args.usernameLines=fit.lines;args.cardWidth=288*scale;args.margin=51*scale;args.shadowRadius=21*scale;args.shadowShift=7*scale;
    nativeQrRequestRest(args,request);return RenderPeerQrImage(std::move(args));
}

// Primary animated_string.h/.cpp, unchanged diff/parts/drawing methods.
// Explicit adapters: source Open Sans style::font metrics and Animations::Simple
// through a GUI-thread QVariantAnimation with the original duration/transition.
namespace qr_animated_string_source {
using float64=double;template<class T>using Fn=std::function<T>;
namespace crl {using time=qint64;}
namespace anim {using transition=std::function<double(const double&,const double&)>;
transition easeOutQuint = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto t = dt - 1, t2 = t * t;
	Assert(!std::isnan(t));
	Assert(!std::isnan(t2));
	const auto result = delta * (t2 * t2 * t + 1);

	Ensures(!std::isnan(result));
	return result;
};
}
namespace style {
struct FontData {
    QFont f;QFontMetricsF metrics;int height,ascent;
    explicit FontData(QFont value):f(std::move(value)),metrics(f),height(qRound(metrics.height())),ascent(qRound(metrics.ascent())){}
    int width(const QString& text)const{return int(std::ceil(metrics.horizontalAdvance(text)));}
};
class font {
public:
    explicit font(QFont value):data_(std::make_shared<FontData>(std::move(value))){}
    const FontData* operator->()const{return data_.get();}
    operator const QFont&()const{return data_->f;}
private:std::shared_ptr<FontData> data_;
};
}
namespace Ui::Animations {
class Simple {
public:
    Simple(){QObject::connect(&animation_,&QVariantAnimation::valueChanged,&animation_,[this]{if(animation_.state()!=QAbstractAnimation::Running)return;const auto callback=callback_;if(callback)callback();});QObject::connect(&animation_,&QVariantAnimation::finished,&animation_,[this]{const auto callback=callback_;if(callback)callback();});}
    void start(Fn<void()> callback,double from,double till,crl::time duration,anim::transition curve){callback_=std::move(callback);from_=from;till_=till;curve_=std::move(curve);animation_.setStartValue(0.);animation_.setEndValue(1.);animation_.setDuration(int(duration));animation_.start();}
    void stop(){animation_.stop();}
    bool animating()const{return animation_.state()==QAbstractAnimation::Running;}
    double value(double rest)const{return animating()?from_+(till_-from_)*curve_(1.,animation_.currentValue().toDouble()):rest;}
private:QVariantAnimation animation_;Fn<void()> callback_;double from_=0.,till_=1.;anim::transition curve_;
};
}
namespace Ui {
class AnimatedString final {
public:
	struct Options {
		bool splitByWords = false;
		bool preserveIndex = false;
		bool startFromEnd = false;
		bool enforceByLetter = false;
		bool moveDown = true;
		float64 moveAmplitude = 0.3;
		crl::time duration = 320;
		anim::transition transition = anim::easeOutQuint;
	};

	AnimatedString(
		const style::font &font,
		Fn<void()> update);
	AnimatedString(
		const style::font &font,
		Fn<void()> update,
		Options options);

	void setText(const QString &text, bool animated = true);
	[[nodiscard]] const QString &text() const;

	void draw(
		QPainter &p,
		int x,
		int y,
		const QColor &color,
		float64 opacity = 1.) const;

	[[nodiscard]] float64 currentWidth() const;
	[[nodiscard]] float64 width() const;
	[[nodiscard]] int height() const;
	[[nodiscard]] bool animating() const;
	void finishAnimating();

private:
	struct Part {
		QString text;
		float64 offset = 0.;
		float64 width = 0.;
		int opposite = -1;
	};

	void setInstant(const QString &text);
	void realSetText(const QString &text);
	void animationCallback();
	void drawPart(
		QPainter &p,
		float64 x,
		float64 baseline,
		const QString &text,
		float64 opacity) const;

	const style::font &_font;
	Fn<void()> _update;
	Options _options;

	QString _currentText;
	QString _oldText;
	std::vector<Part> _currentParts;
	std::vector<Part> _oldParts;
	float64 _currentWidth = 0.;
	float64 _oldWidth = 0.;

	std::optional<QString> _scheduled;
	bool _started = false;

	Ui::Animations::Simple _animation;

};

namespace {

enum class RegionType {
	Equal,
	New,
	Old,
};

struct Region {
	RegionType type = RegionType::Equal;
	QString text;
};

[[nodiscard]] std::vector<QString> Tokenize(
		const QString &text,
		bool splitByWords) {
	auto result = std::vector<QString>();
	const auto length = int(text.size());
	if (!splitByWords) {
		result.reserve(length);
		for (auto i = 0; i != length; ++i) {
			result.push_back(text.mid(i, 1));
		}
		return result;
	}
	auto start = 0;
	for (auto i = 0; i <= length; ++i) {
		if (i == length || text[i] == QChar(' ')) {
			result.push_back(
				text.mid(start, i - start + (i < length ? 1 : 0)));
			start = i + 1;
		}
	}
	return result;
}

[[nodiscard]] QString Join(
		const std::vector<QString> &tokens,
		int from,
		int to) {
	auto result = QString();
	for (auto i = from; i != to; ++i) {
		result += tokens[i];
	}
	return result;
}

void AppendPart(
		std::vector<Region> &regions,
		RegionType type,
		const QString &text,
		bool enforceByLetter) {
	if (enforceByLetter && text.size() > 1) {
		for (auto i = 0; i != int(text.size()); ++i) {
			regions.push_back({ type, text.mid(i, 1) });
		}
	} else {
		regions.push_back({ type, text });
	}
}

[[nodiscard]] std::vector<Region> Diff(
		const std::vector<QString> &oldTokens,
		const std::vector<QString> &newTokens,
		const AnimatedString::Options &options) {
	auto regions = std::vector<Region>();
	const auto oldLength = int(oldTokens.size());
	const auto newLength = int(newTokens.size());
	const auto equals = [&](int newIndex, int oldIndex) {
		return (newIndex >= 0)
			&& (oldIndex >= 0)
			&& (newIndex < newLength)
			&& (oldIndex < oldLength)
			&& (newTokens[newIndex] == oldTokens[oldIndex]);
	};
	const auto enforceByLetter = options.enforceByLetter;

	const auto minLength = std::min(newLength, oldLength);
	if (!options.preserveIndex) {
		auto astart = 0;
		auto bstart = 0;
		auto equal = true;
		auto a = 0;
		auto b = 0;
		for (; a <= minLength; ++a) {
			const auto thisEqual = (a < minLength) && equals(a, b);
			if (equal != thisEqual || a == minLength) {
				if (a == minLength) {
					a = newLength;
					b = oldLength;
				}
				const auto alen = a - astart;
				const auto blen = b - bstart;
				if (alen > 0 || blen > 0) {
					if (alen == blen && equal) {
						regions.push_back({
							RegionType::Equal,
							Join(newTokens, astart, a),
						});
					} else {
						if (alen > 0) {
							AppendPart(
								regions,
								RegionType::New,
								Join(newTokens, astart, a),
								enforceByLetter);
						}
						if (blen > 0) {
							AppendPart(
								regions,
								RegionType::Old,
								Join(oldTokens, bstart, b),
								enforceByLetter);
						}
					}
				}
				equal = thisEqual;
				astart = a;
				bstart = b;
			}
			if (thisEqual) {
				++b;
			}
		}
		return regions;
	}

	if (options.startFromEnd) {
		auto indexes = std::vector<int>();
		auto equal = true;
		auto start = 0;
		auto eq = true;
		for (auto i = 0; i <= minLength; ++i) {
			const auto a = newLength - i - 1;
			const auto b = oldLength - i - 1;
			const auto thisEqual = (a >= 0) && (b >= 0) && equals(a, b);
			if (equal != thisEqual || i == minLength) {
				if (i - start > 0) {
					if (indexes.empty()) {
						eq = equal;
					}
					indexes.push_back(i - start);
				}
				equal = thisEqual;
				start = i;
			}
		}
		auto a = newLength - minLength;
		auto b = oldLength - minLength;
		if (a > 0) {
			AppendPart(
				regions,
				RegionType::New,
				Join(newTokens, 0, a),
				enforceByLetter);
		}
		if (b > 0) {
			AppendPart(
				regions,
				RegionType::Old,
				Join(oldTokens, 0, b),
				enforceByLetter);
		}
		for (auto i = int(indexes.size()) - 1; i >= 0; --i) {
			const auto count = indexes[i];
			if (((i % 2) == 0) == eq) {
				regions.push_back({
					RegionType::Equal,
					(newLength > oldLength)
						? Join(newTokens, a, a + count)
						: Join(oldTokens, b, b + count),
				});
			} else {
				AppendPart(
					regions,
					RegionType::New,
					Join(newTokens, a, a + count),
					enforceByLetter);
				AppendPart(
					regions,
					RegionType::Old,
					Join(oldTokens, b, b + count),
					enforceByLetter);
			}
			a += count;
			b += count;
		}
		return regions;
	}

	auto equal = true;
	auto start = 0;
	for (auto i = 0; i <= minLength; ++i) {
		const auto thisEqual = (i < minLength) && equals(i, i);
		if (equal != thisEqual || i == minLength) {
			if (i - start > 0) {
				if (equal) {
					AppendPart(
						regions,
						RegionType::Equal,
						Join(newTokens, start, i),
						enforceByLetter);
				} else {
					AppendPart(
						regions,
						RegionType::New,
						Join(newTokens, start, i),
						enforceByLetter);
					AppendPart(
						regions,
						RegionType::Old,
						Join(oldTokens, start, i),
						enforceByLetter);
				}
			}
			equal = thisEqual;
			start = i;
		}
	}
	if (newLength - minLength > 0) {
		AppendPart(
			regions,
			RegionType::New,
			Join(newTokens, minLength, newLength),
			enforceByLetter);
	}
	if (oldLength - minLength > 0) {
		AppendPart(
			regions,
			RegionType::Old,
			Join(oldTokens, minLength, oldLength),
			enforceByLetter);
	}
	return regions;
}

} // namespace

AnimatedString::AnimatedString(
	const style::font &font,
	Fn<void()> update)
: AnimatedString(font, std::move(update), Options()) {
}

AnimatedString::AnimatedString(
	const style::font &font,
	Fn<void()> update,
	Options options)
: _font(font)
, _update(std::move(update))
, _options(std::move(options)) {
}

const QString &AnimatedString::text() const {
	return _currentText;
}

void AnimatedString::setText(const QString &text, bool animated) {
	if (!_started) {
		animated = false;
	}
	_started = true;
	if (!animated) {
		_scheduled.reset();
		_animation.stop();
		setInstant(text);
		if (_update) {
			_update();
		}
		return;
	} else if (text == _currentText) {
		return;
	} else if (_animation.animating()) {
		_scheduled = text;
		return;
	}
	realSetText(text);
}

void AnimatedString::setInstant(const QString &text) {
	_currentText = text;
	_oldText = QString();
	_currentParts.clear();
	_oldParts.clear();
	_oldWidth = 0.;
	if (text.isEmpty()) {
		_currentWidth = 0.;
	} else {
		const auto width = float64(_font->width(text));
		_currentParts.push_back({ text, 0., width, -1 });
		_currentWidth = width;
	}
}

void AnimatedString::realSetText(const QString &text) {
	_scheduled.reset();
	_oldText = _currentText;
	_currentText = text;

	const auto regions = Diff(
		Tokenize(_oldText, _options.splitByWords),
		Tokenize(_currentText, _options.splitByWords),
		_options);

	_currentParts.clear();
	_oldParts.clear();
	_currentWidth = _oldWidth = 0.;
	for (const auto &region : regions) {
		const auto width = float64(_font->width(region.text));
		if (region.type == RegionType::Equal) {
			const auto currentIndex = int(_currentParts.size());
			const auto oldIndex = int(_oldParts.size());
			_currentParts.push_back({
				region.text,
				_currentWidth,
				width,
				oldIndex,
			});
			_oldParts.push_back({
				region.text,
				_oldWidth,
				width,
				currentIndex,
			});
			_currentWidth += width;
			_oldWidth += width;
		} else if (region.type == RegionType::New) {
			_currentParts.push_back({
				region.text,
				_currentWidth,
				width,
				-1,
			});
			_currentWidth += width;
		} else {
			_oldParts.push_back({ region.text, _oldWidth, width, -1 });
			_oldWidth += width;
		}
	}

	_animation.start(
		[=] { animationCallback(); },
		0.,
		1.,
		_options.duration,
		_options.transition);
}

void AnimatedString::animationCallback() {
	if (_update) {
		_update();
	}
	if (!_animation.animating()) {
		_oldParts.clear();
		_oldText = QString();
		_oldWidth = 0.;
		if (_scheduled) {
			const auto next = *_scheduled;
			_scheduled.reset();
			if (next != _currentText) {
				realSetText(next);
			}
		}
	}
}

void AnimatedString::drawPart(
		QPainter &p,
		float64 x,
		float64 baseline,
		const QString &text,
		float64 opacity) const {
	if (opacity <= 0. || text.isEmpty()) {
		return;
	}
	p.setOpacity(std::clamp(opacity, 0., 1.));
	p.drawText(QPointF(x, baseline), text);
}

void AnimatedString::draw(
		QPainter &p,
		int x,
		int y,
		const QColor &color,
		float64 opacity) const {
	if (_currentParts.empty() && _oldParts.empty()) {
		return;
	}
	const auto t = _animation.value(1.);
	const auto crossfade = _animation.animating() && !_oldParts.empty();
	const auto initial = p.opacity();
	p.setFont(_font);
	p.setPen(color);
	const auto baseline = y + _font->ascent;
	if (!crossfade) {
		for (const auto &part : _currentParts) {
			drawPart(
				p,
				x + part.offset,
				baseline,
				part.text,
				initial * opacity);
		}
		p.setOpacity(initial);
		return;
	}

	const auto amplitude = _font->height * _options.moveAmplitude;
	const auto direction = _options.moveDown ? 1. : -1.;
	for (const auto &part : _currentParts) {
		const auto opposite = part.opposite;
		if (opposite >= 0) {
			const auto &old = _oldParts[opposite];
			const auto px = old.offset + (part.offset - old.offset) * t;
			drawPart(p, x + px, baseline, part.text, initial * opacity);
		} else {
			const auto py = -amplitude * (1. - t) * direction;
			drawPart(
				p,
				x + part.offset,
				baseline + py,
				part.text,
				initial * opacity * t);
		}
	}
	for (const auto &part : _oldParts) {
		if (part.opposite >= 0) {
			continue;
		}
		const auto py = amplitude * t * direction;
		drawPart(
			p,
			x + part.offset,
			baseline + py,
			part.text,
			initial * opacity * (1. - t));
	}
	p.setOpacity(initial);
}

float64 AnimatedString::currentWidth() const {
	if (!_oldParts.empty() && _animation.animating()) {
		const auto t = _animation.value(1.);
		return _oldWidth + (_currentWidth - _oldWidth) * t;
	}
	return _currentWidth;
}

float64 AnimatedString::width() const {
	return _currentWidth;
}

int AnimatedString::height() const {
	return _font->height;
}

bool AnimatedString::animating() const {
	return _animation.animating();
}

void AnimatedString::finishAnimating() {
	if (_scheduled) {
		const auto next = *_scheduled;
		_scheduled.reset();
		setInstant(next);
	}
	_animation.stop();
	_oldParts.clear();
	_oldText = QString();
	_oldWidth = 0.;
}


} // namespace Ui
} // namespace qr_animated_string_source



namespace {
namespace Field=native_peer_qr_source::qr_field_port;
class NativeQrMedia final:public Field::Ui::Text::CustomEmoji {
public:
    NativeQrMedia(QString key,int frame,NativeQrArtSource::Frame factory):key_(std::move(key)),frame_(frame),factory_(std::move(factory)){}
    int width()const override{return frame_;}
    bool ready()const override{return !frame(0,true,true,Qt::white).isNull();}
    void paint(QPainter& p,const Field::Ui::Text::EmojiPaintContext& args)override{
        const auto image=frame(args.now,args.paused,args.internal.forceFirstFrame,args.textColor);
        if(!image.isNull())p.drawImage(QRectF(args.position,QSizeF(frame_,frame_)),image);
    }
private:
    QImage frame(qint64 now,bool paused,bool first,QColor color)const {
        if(factory_)return factory_(key_,frame_,now,paused,first,color);
        if(key_.startsWith("default:"))return desktop_assets::native_emoji_pixmap(key_.mid(8),frame_,Field::style::DevicePixelRatio()).toImage();
        return {}; // Unavailable custom/gift media never becomes invented artwork.
    }
    QString key_;int frame_;NativeQrArtSource::Frame factory_;
};
Field::Ui::PeerQrEmojiSource nativeQrEmojiSource(std::shared_ptr<NativeQrArtSource> art){
    return {.factory=[art](QStringView key,const Field::Ui::Text::MarkedContext&){
        NativeQrArtSource::Frame factory=[art](QString key,int side,qint64 now,bool paused,bool first,QColor color){
            if(art->emoji)return art->emoji(key,side,now,paused,first,color);
            return key.startsWith("default:")?desktop_assets::native_emoji_pixmap(key.mid(8),side,Field::style::DevicePixelRatio()).toImage():QImage();
        };
        // Isolated=(largeEmojiSize36+2*outline1)*1.12 rounded=43.
        return std::make_unique<NativeQrMedia>(key.toString(),43,std::move(factory));
    },.frameSize=43};
}
Field::Ui::PeerQrGiftSource nativeQrGiftSource(std::shared_ptr<NativeQrArtSource> art){
    auto factory=[art](bool model,int frame){return [art,model,frame](QStringView key,std::function<void()>){
        NativeQrArtSource::Frame get=[art,model](QString key,int side,qint64 now,bool paused,bool first,QColor color){const auto& get=model?art->model:art->pattern;return get?get(key,side,now,paused,first,color):QImage();};
        return std::make_unique<NativeQrMedia>(key.toString(),frame,std::move(get));
    };};
    // Large=round((18*4/3)*1.12)=27; symbol placement remains source20px.
    return {.model=factory(true,116),.pattern=factory(false,27),.patternFrame=27};
}
Field::Ui::PeerQrGiftLook nativeQrGiftLook(const NativeQrGiftLook& look){return {look.id,look.model,look.pattern,look.patternColor};}
struct NativeQrFieldGuard {
    bool disabled;int ratio;
    NativeQrFieldGuard(bool enabled,int dpr):disabled(Field::anim::disabled),ratio(Field::style::ratio){Field::anim::disabled=!enabled;Field::style::ratio=dpr;}
    ~NativeQrFieldGuard(){Field::anim::disabled=disabled;Field::style::ratio=ratio;}
};
void nativeQrRestArgs(native_peer_qr_source::Ui::PeerQrImageArgs& args,const Field::Ui::PeerQrEmojiField* emoji,const Field::Ui::PeerQrGiftField* gift,double scale,QPointF offset){
    if(emoji)args.emoji=emoji->prepareRest({80*scale,66*scale,32*scale,3*scale,10*scale,3*scale});
    if(gift)args.gift=gift->prepareRest({78*scale,150*scale,132*scale,16*scale,20*scale,39*scale,33*scale,17*scale,14*scale});
    args.layerOffset=offset*scale;args.layerBand=98*scale;
}
void nativeQrRequestRest(native_peer_qr_source::Ui::PeerQrImageArgs& args,const NativePeerQrImageRequest& request){
    if(request.appearance.emoji.isEmpty())return;
    NativeQrFieldGuard guard(false,1);
    Field::Ui::PeerQrEmojiField field(nativeQrEmojiSource(std::make_shared<NativeQrArtSource>()),[]{});
    field.setTextColor(native_peer_qr_colors(request.appearance).foreground);
    field.setPicks({request.appearance.emoji.begin(),request.appearance.emoji.end()},Field::Ui::PeerQrEmojiChange::Instant,Field::crl::now());
    nativeQrRestArgs(args,&field,nullptr,request.scale,{});
}
}

struct NativePeerQrSurface::State {
    NativePeerQrAppearance appearance;
    native_peer_qr_source::Ui::PeerQrAppearance sourceAppearance{.edge=appearance.edge,.center=appearance.center};
    native_peer_qr_source::Ui::PeerQrColors targetColors=native_peer_qr_source::Ui::ComputePeerQrColors(sourceAppearance),shownColors=targetColors;
    QImage qrMask;
    struct Wave {QImage from,clean;native_peer_qr_source::Ui::PeerQrColors colorsFrom;QColor tint;QPointF center;double farthest=0.;qint64 startedAt=0;};
    std::optional<Wave> wave;
    std::unique_ptr<Field::Ui::PeerQrGiftField> giftLeaving;
    bool fieldLeaving=false,entryPending=false;
    qint64 dipStarted=0;
    std::shared_ptr<NativeQrArtSource> art=std::make_shared<NativeQrArtSource>();
    std::function<std::vector<NativeQrControlShape>()> controls;
    std::unique_ptr<Field::Ui::PeerQrEmojiField> emoji;
    std::unique_ptr<Field::Ui::PeerQrGiftField> gift;
    Field::Ui::PeerQrLayerMotion layer;
    qint64 fieldStarted=Field::crl::now();
    QString link,label;
    bool countdown=false,animated=true,backgroundEnabled=true,emojiEnabled=true,giftEnabled=true;
    qint64 fieldFrozen=0,fieldShift=0;
    QRect geometry;
    std::optional<std::pair<QPointF,double>> placement;
    native_peer_qr_source::Ui::CardLayout layout;
    native_peer_qr_source::Ui::CardContent content;
    std::optional<native_peer_qr_source::Ui::QrSwap> swap;
    QElapsedTimer elapsed;
    QTimer timer;
    qint64 started=0;
    qint64 bounceStarted=0;
    int ratio=0;
    QImage cleanBackdrop;
    QColor cleanEdge,cleanCenter;
    QPointF cleanAnchor;
    double cleanRadius=0.;
    std::optional<qr_animated_string_source::style::font> countdownFont;
    std::vector<std::unique_ptr<qr_animated_string_source::Ui::AnimatedString>> countdownGlyphs;
    State(){elapsed.start();timer.setInterval(16);timer.setTimerType(Qt::PreciseTimer);}
};

struct NativeQrSurfaceEffects;
namespace surface_effects_source {
using namespace native_peer_qr_source;
using namespace native_peer_qr_source::Ui;
using namespace native_peer_qr_source::qr_field_port::Ui;
namespace crl {
using Field::crl::time;using Field::crl::now;
template<class T,class F>auto guard(T* facade,F){return [weak=QPointer<NativePeerQrSurface>(&facade->host)]{if(weak)weak->update();};}
}
namespace base=Field::base;
namespace anim {
enum class type {normal,instant};
bool Disabled(){return Field::anim::Disabled();}
using native_peer_qr_source::anim::easeOutCubic;
}
namespace style {
int DevicePixelRatio(){return Field::style::DevicePixelRatio();}
QImage colorizeImage(const QImage& source,QColor color){return native_peer_qr_source::style::colorizeImage(source,color);}
}
namespace st {constexpr int peerQrWaveBlend=190;}
}
struct NativeQrSurfaceEffects {
    using PeerQrAppearance=native_peer_qr_source::Ui::PeerQrAppearance;
    using PeerQrColors=native_peer_qr_source::Ui::PeerQrColors;
    using PeerQrEmojiChange=Field::Ui::PeerQrEmojiChange;
    using PeerQrGiftField=Field::Ui::PeerQrGiftField;
    using Wave=NativePeerQrSurface::State::Wave;
    NativePeerQrSurface& host;NativePeerQrSurface::State& state;
    PeerQrAppearance& _appearance;PeerQrColors& _colors;PeerQrColors& _shownColors;
    std::unique_ptr<Field::Ui::PeerQrEmojiField>& _field;
    std::unique_ptr<Field::Ui::PeerQrGiftField>& _giftField;
    std::unique_ptr<Field::Ui::PeerQrGiftField>& _giftLeaving;
    bool& _fieldLeaving;bool& _entryPending;
    std::optional<Wave>& _wave;QRect& _cardGeometry;qint64& _dipStartedAt;
    qint64 _startedAt;
    Field::Ui::PeerQrEmojiSource _emojiSource;
    Field::Ui::PeerQrGiftSource _giftSource;
    struct Bounce {NativePeerQrSurface::State& state;void operator=(qint64 now){state.bounceStarted=now-state.fieldStarted;}} _bounceStartedAt;
    struct Card {native_peer_qr_source::Ui::CardContent& content;native_peer_qr_source::Ui::CardLayout& layout;QImage& qrMask;} card;
    Card* _card;
    struct Changes {NativePeerQrSurface& host;void fire_copy(const PeerQrColors&){if(host.colorsChanged)host.colorsChanged();}} _colorsChanges;
    NativeQrSurfaceEffects(NativePeerQrSurface& value):host(value),state(*value.state_),_appearance(state.sourceAppearance),_colors(state.targetColors),_shownColors(state.shownColors),_field(state.emoji),_giftField(state.gift),_giftLeaving(state.giftLeaving),_fieldLeaving(state.fieldLeaving),_entryPending(state.entryPending),_wave(state.wave),_cardGeometry(state.geometry),_dipStartedAt(state.dipStarted),_startedAt(state.started>0?state.fieldStarted+state.started:0),_emojiSource(nativeQrEmojiSource(state.art)),_giftSource(nativeQrGiftSource(state.art)),_bounceStartedAt{state},card{state.content,state.layout,state.qrMask},_card(&card),_colorsChanges{host}{}
    QSize size()const{return host.size();}QRect rect()const{return host.rect();}
    QRectF cardRect()const{const auto point=state.placement?state.placement->first:QPointF(state.geometry.topLeft());const auto scale=state.placement?state.placement->second:1.;return QRectF(point,QSizeF(state.geometry.size())*scale);}
    QRect cardUpdateRect()const{return cardRect().toAlignedRect();}
    void update(){host.update();}void update(QRect area){host.update(area);}
    void updateField(){host.update();}void checkAnimation(){host.animate();}
    void composeNow(){host.prepareBackdrop();}
    void paintBackground(QPainter& p,QRect)const{host.prepareBackdrop();p.drawImage(host.rect(),state.cleanBackdrop,state.cleanBackdrop.rect());}
    Field::Ui::PeerQrEmojiPaint fieldArgs(qint64 now)const{return {.falloff={QRectF(rect()),98.},.origin=QRectF(state.geometry).center()+state.layer.offset(),.card=cardRect(),.now=now,.elapsed=std::max(qint64(0),(state.backgroundEnabled?state.elapsed.elapsed():state.fieldFrozen)-state.started-state.fieldShift),.paused=!state.emojiEnabled};}
    void paintField(QPainter& p,qint64 now,const QPainterPath&){if(!_field)return;p.save();if(_fieldLeaving&&_wave){QPainterPath circle;circle.addEllipse(_wave->center,native_peer_qr_source::Ui::WaveRadius(_wave->farthest,std::clamp((now-_wave->startedAt)/600.,0.,1.)),native_peer_qr_source::Ui::WaveRadius(_wave->farthest,std::clamp((now-_wave->startedAt)/600.,0.,1.)));native_peer_qr_source::Ui::ClipOutside(p,QRectF(rect()),circle);}_field->paint(p,fieldArgs(now));p.restore();}
    void paintGift(QPainter& p,Field::Ui::PeerQrGiftField* field,qint64 now,bool leaving,const QPainterPath&){if(!field)return;p.save();if(leaving&&_wave){const auto radius=native_peer_qr_source::Ui::WaveRadius(_wave->farthest,std::clamp((now-_wave->startedAt)/600.,0.,1.));QPainterPath circle;circle.addEllipse(_wave->center,radius,radius);native_peer_qr_source::Ui::ClipOutside(p,QRectF(rect()),circle);}auto args=fieldArgs(now);args.paused=!state.giftEnabled;field->paint(p,args);p.restore();}
    void setAppearance(PeerQrAppearance appearance,surface_effects_source::anim::type animated);
    void setShownColors(const PeerQrColors& colors);
    void ensureField();void recolorQr();void updateWave(qint64 now);
    void paintWave(QPainter&,qint64,const QPainterPath&)const;
    void paintClean(QPainter&,qint64,QRect,const std::vector<QRect>&)const;
    QImage currentPicture(qint64,bool)const;
    void startFieldEntry(qint64);
};

void NativeQrSurfaceEffects::setAppearance(
		PeerQrAppearance appearance,
		surface_effects_source::anim::type animated) {
    using namespace surface_effects_source;

	if (_appearance == appearance) {
		return;
	}
	using Change = PeerQrEmojiChange;
	const auto now = surface_effects_source::crl::now();
	const auto animatedNow = (animated == surface_effects_source::anim::type::normal)
		&& !surface_effects_source::anim::Disabled()
		&& (_startedAt > 0);
	const auto wasEmoji = !_appearance.emoji.empty();
	const auto isEmoji = !appearance.emoji.empty();
	const auto change = animatedNow ? Change::Swap : Change::Instant;
	if (isEmoji
		&& !_fieldLeaving
		&& SameBackdrop(_appearance, appearance)) {
		const auto entering = !_field;
		_appearance = std::move(appearance);
		ensureField();
		if (entering) {
			_field->setPicks(
				_appearance.emoji,
				animatedNow ? Change::Entry : Change::Instant,
				now);
			if (animatedNow) {
				_field->startEntry(now);
			}
		} else {
			_field->setPicks(_appearance.emoji, change, now);
		}
		if (animatedNow) {
			_dipStartedAt = now;
		}
		checkAnimation();
		return;
	}
	const auto wave = animatedNow && !_cardGeometry.isEmpty();
	auto from = wave ? currentPicture(now, false) : QImage();
	auto clean = (wave && _wave && !_wave->clean.isNull())
		? currentPicture(now, true)
		: QImage();
	if (wave && (_fieldLeaving || _giftLeaving)) {
		if (clean.isNull()) {
			clean = from;
		}
		auto p = QPainter(&from);
		if (_fieldLeaving) {
			paintField(p, now, QPainterPath());
		}
		if (_giftLeaving) {
			paintGift(p, _giftLeaving.get(), now, true, QPainterPath());
		}
		p.end();
		if (surface_effects_source::base::take(_fieldLeaving)) {
			_field = nullptr;
		}
		_giftLeaving = nullptr;
	}
	_appearance = std::move(appearance);
	if (isEmoji) {
		const auto entering = !wasEmoji || !_field;
		ensureField();
		if (entering) {
			_field->setPicks(
				_appearance.emoji,
				wave ? Change::Entry : Change::Instant,
				now);
			_entryPending = wave;
		} else {
			_field->setPicks(_appearance.emoji, change, now);
		}
		_fieldLeaving = false;
	} else if (_field) {
		_entryPending = false;
		_fieldLeaving = wave;
		if (!wave) {
			_field = nullptr;
		}
	}
	if (_giftField && _giftField->look() != _appearance.gift) {
		_giftLeaving = surface_effects_source::base::take(_giftField);
	}
	if (!wave) {
		_giftLeaving = nullptr;
	}
	if (_appearance.gift && !_giftField) {
		_giftField = std::make_unique<PeerQrGiftField>(
			_giftSource,
			_appearance.gift,
			surface_effects_source::crl::guard(this, [=] { updateField(); }),
			!wave);
		_entryPending = _entryPending || wave;
		checkAnimation();
	}
	_colors = ComputePeerQrColors(_appearance);
	composeNow();
	if (isEmoji) {
		_field->setTextColor(_colors.foreground);
	}
	if (!wave) {
		_wave = std::nullopt;
		if (surface_effects_source::base::take(_entryPending)) {
			startFieldEntry(now);
		}
		setShownColors(_colors);
		return;
	}
	const auto center = cardRect().center();
	_wave = Wave{
		.from = std::move(from),
		.clean = std::move(clean),
		.colorsFrom = _shownColors,
		.tint = ComputeWaveTint(_appearance),
		.center = center,
		.farthest = FarthestCorner(center, QSizeF(size())),
		.startedAt = now,
	};
	_bounceStartedAt = now;
	checkAnimation();
}
void NativeQrSurfaceEffects::setShownColors(const PeerQrColors &colors) {
    using namespace surface_effects_source;

	if (_shownColors == colors) {
		return;
	}
	_shownColors = colors;
	recolorQr();
	_colorsChanges.fire_copy(_shownColors);
}
void NativeQrSurfaceEffects::ensureField() {
    using namespace surface_effects_source;

	if (_field) {
		return;
	}
	_field = std::make_unique<PeerQrEmojiField>(
		_emojiSource,
		surface_effects_source::crl::guard(this, [=] { updateField(); }));
	_field->setTextColor(_colors.foreground);
	checkAnimation();
}
void NativeQrSurfaceEffects::recolorQr() {
    using namespace surface_effects_source;

	auto &content = _card->content;
	content.ink = _shownColors.ink;
	update(cardUpdateRect());
	if (content.data.size <= 0) {
		return;
	}
	const auto side = _card->layout.qr.width();
	const auto ratio = surface_effects_source::style::DevicePixelRatio();
	if (_shownColors == _colors) {
		_card->qrMask = QImage();
		content.qr = PrepareQrImage(content.data, side, content.ink, ratio);
		return;
	} else if (_card->qrMask.isNull()) {
		_card->qrMask = PrepareQrImage(
			content.data,
			side,
			QColor(255, 255, 255),
			ratio);
	}
	content.qr = surface_effects_source::style::colorizeImage(_card->qrMask, content.ink);
	content.qr.setDevicePixelRatio(ratio);
}
void NativeQrSurfaceEffects::updateWave(surface_effects_source::crl::time now) {
    using namespace surface_effects_source;

	const auto progress = surface_effects_source::anim::Disabled()
		? 1.
		: std::clamp(
			float64(now - _wave->startedAt) / kWaveDuration,
			0.,
			1.);
	const auto radius = WaveRadius(_wave->farthest, progress);
	if (_entryPending && radius >= _wave->farthest) {
		_entryPending = false;
		startFieldEntry(now);
	}
	if (progress >= 1.) {
		_wave = std::nullopt;
		if (surface_effects_source::base::take(_fieldLeaving)) {
			_field = nullptr;
		}
		_giftLeaving = nullptr;
		setShownColors(_colors);
		return;
	}
	const auto blend = surface_effects_source::anim::easeOutCubic(
		1.,
		std::clamp(radius / surface_effects_source::st::peerQrWaveBlend, 0., 1.));
	setShownColors((blend >= 1.)
		? _colors
		: MixColors(_wave->colorsFrom, _colors, blend));
}
void NativeQrSurfaceEffects::paintWave(
		QPainter &p,
		surface_effects_source::crl::time now,
		const QPainterPath &clean) const {
    using namespace surface_effects_source;

	const auto &wave = *_wave;
	const auto progress = std::clamp(
		float64(now - wave.startedAt) / kWaveDuration,
		0.,
		1.);
	const auto radius = WaveRadius(wave.farthest, progress);
	if (radius < wave.farthest) {
		auto hq = PainterHighQualityEnabler(p);
		p.drawImage(0, 0, wave.from);
		if (!wave.clean.isNull() && !clean.isEmpty()) {
			p.save();
			p.setClipPath(clean, Qt::IntersectClip);
			p.drawImage(0, 0, wave.clean);
			p.restore();
		}
		auto circle = QPainterPath();
		circle.addEllipse(wave.center, radius, radius);
		p.save();
		p.setClipPath(circle);
		paintBackground(p, circle.boundingRect().toAlignedRect());
		p.restore();
	} else {
		paintBackground(p, rect());
	}
	PaintWaveGlow(p, rect(), rect(), wave.center, radius, progress, wave.tint);
}
void NativeQrSurfaceEffects::paintClean(
		QPainter &p,
		surface_effects_source::crl::time now,
		QRect area,
		const std::vector<QRect> &parts) const {
    using namespace surface_effects_source;

	if (!_wave) {
		paintBackground(p, area);
		return;
	}
	const auto &wave = *_wave;
	const auto progress = std::clamp(
		float64(now - wave.startedAt) / kWaveDuration,
		0.,
		1.);
	const auto radius = WaveRadius(wave.farthest, progress);
	const auto &old = wave.clean.isNull() ? wave.from : wave.clean;
	const auto side = (radius < wave.farthest)
		? CircleSide(wave.center, radius, parts)
		: WaveSide::Inside;
	if (side == WaveSide::Inside) {
		paintBackground(p, area);
	} else if (side == WaveSide::Outside) {
		p.drawImage(0, 0, old);
	} else {
		auto circle = QPainterPath();
		circle.addEllipse(wave.center, radius, radius);
		p.save();
		// each pixel gets exactly one of the two pictures
		p.setRenderHint(QPainter::Antialiasing, false);
		p.save();
		ClipOutside(p, QRectF(area), circle);
		p.drawImage(0, 0, old);
		p.restore();
		p.setClipPath(circle, Qt::IntersectClip);
		paintBackground(p, area);
		p.restore();
	}
	PaintWaveGlow(p, rect(), area, wave.center, radius, progress, wave.tint);
}
QImage NativeQrSurfaceEffects::currentPicture(surface_effects_source::crl::time now, bool clean) const {
    using namespace surface_effects_source;

	const auto ratio = surface_effects_source::style::DevicePixelRatio();
	auto result = QImage(size() * ratio, QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	if (_wave) {
		auto area = QPainterPath();
		if (clean) {
			area.addRect(QRectF(rect()));
		}
		paintWave(p, now, area);
	} else {
		paintBackground(p, rect());
	}
	p.end();
	return result;
}
void NativeQrSurfaceEffects::startFieldEntry(surface_effects_source::crl::time now) {
    using namespace surface_effects_source;

	if (_field && !_fieldLeaving) {
		_field->startEntry(now);
	}
	if (_giftField) {
		_giftField->startEntry(now);
	}
}
NativePeerQrSurface::NativePeerQrSurface(QWidget* parent):QWidget(parent),state_(std::make_unique<State>()){
    setObjectName("peerQrSurface");setAttribute(Qt::WA_OpaquePaintEvent);setAutoFillBackground(false);
    connect(&state_->timer,&QTimer::timeout,this,[this]{NativeQrFieldGuard guard(state_->animated,native_peer_qr_device_ratio(devicePixelRatioF()));if(state_->wave)NativeQrSurfaceEffects(*this).updateWave(Field::crl::now());update();});
}
NativePeerQrSurface::~NativePeerQrSurface()=default;
void NativePeerQrSurface::setContent(QString link,QString label,bool countdown){
    if(!countdown)label=label.toUpper();
    const bool cardChanged=state_->link!=link||state_->label.isEmpty()!=label.isEmpty();
    const bool labelChanged=state_->label!=label||state_->countdown!=countdown;
    const bool animateDigits=state_->countdown&&countdown&&state_->label!="0:00"&&label!="0:00"&&state_->animated;
    const bool linkChanged=state_->link!=link;
    if(linkChanged){
        if(state_->animated&&isVisible()&&!link.isEmpty()&&!state_->content.qr.isNull()){
            const auto start=state_->elapsed.elapsed()+native_peer_qr_source::Ui::kSwapDelay;
            state_->swap=native_peer_qr_source::Ui::QrSwap{state_->content.qr,state_->content.data,start};state_->bounceStarted=start;
        }else{state_->swap.reset();state_->bounceStarted=0;}
    }
    state_->link=std::move(link);state_->label=std::move(label);state_->countdown=countdown;
    setProperty("qrPayload",state_->link);setProperty("qrUsername",state_->label);
    if(cardChanged){refreshCard();}else if(labelChanged)refreshLabel(animateDigits);
    animate();update();
}
void NativePeerQrSurface::setCardGeometry(QRect card){if(state_->geometry==card)return;state_->geometry=card;refreshCard();update();}
void NativePeerQrSurface::setCardPlacement(QPointF topLeft,double scale){if(!std::isfinite(scale)||scale<=0)return;state_->placement=std::pair{topLeft,scale};update();}
void NativePeerQrSurface::resetCardPlacement(){state_->placement.reset();update();}
void NativePeerQrSurface::setAppearance(NativePeerQrAppearance appearance){
    if(!appearance.edge.isValid()||!appearance.center.isValid()||state_->appearance==appearance)return;
    NativeQrFieldGuard guard(state_->animated,native_peer_qr_device_ratio(devicePixelRatioF()));
    state_->appearance=std::move(appearance);
    native_peer_qr_source::Ui::PeerQrAppearance value{.edge=state_->appearance.edge,.center=state_->appearance.center,.emoji={state_->appearance.emoji.begin(),state_->appearance.emoji.end()},.gift=nativeQrGiftLook(state_->appearance.gift)};
    QPointer<NativePeerQrSurface> weak(this);NativeQrSurfaceEffects(*this).setAppearance(std::move(value),state_->animated?surface_effects_source::anim::type::normal:surface_effects_source::anim::type::instant);
    if(weak){animate();update();}
}
void NativePeerQrSurface::setArtSource(NativeQrArtSource source){
    *state_->art=std::move(source);
    if(state_->emoji)state_->emoji->setSource(nativeQrEmojiSource(state_->art));
    if(state_->gift)state_->gift->setSource(nativeQrGiftSource(state_->art));
    if(state_->giftLeaving)state_->giftLeaving->setSource(nativeQrGiftSource(state_->art));
    update();
}
void NativePeerQrSurface::setControlShapes(std::function<std::vector<NativeQrControlShape>()> source){state_->controls=std::move(source);update();}
void NativePeerQrSurface::mousePressEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&(!state_->appearance.emoji.isEmpty()||state_->gift)&&!QRectF(state_->geometry).contains(event->position())){
        state_->layer.press(event->position(),state_->fieldStarted+state_->elapsed.elapsed());event->accept();return;
    }QWidget::mousePressEvent(event);
}
void NativePeerQrSurface::mouseMoveEvent(QMouseEvent* event){
    if(state_->layer.pressed()){state_->layer.move(event->position(),state_->fieldStarted+state_->elapsed.elapsed());update();event->accept();return;}QWidget::mouseMoveEvent(event);
}
void NativePeerQrSurface::mouseReleaseEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&state_->layer.pressed()){state_->layer.release(state_->fieldStarted+state_->elapsed.elapsed(),state_->animated);update();event->accept();return;}QWidget::mouseReleaseEvent(event);
}
void NativePeerQrSurface::setAnimationsEnabled(bool enabled){setAnimationOptions(enabled,enabled,enabled,enabled);}
void NativePeerQrSurface::setAnimationOptions(bool interface,bool background,bool emoji,bool gifts){
    const auto now=state_->elapsed.elapsed();
    if(state_->backgroundEnabled&&!background)state_->fieldFrozen=now;
    else if(!state_->backgroundEnabled&&background){state_->fieldShift+=now-state_->fieldFrozen;state_->fieldFrozen=0;}
    state_->animated=interface;state_->backgroundEnabled=background;state_->emojiEnabled=emoji;state_->giftEnabled=gifts;
    NativeQrFieldGuard guard(interface,native_peer_qr_device_ratio(devicePixelRatioF()));QPointer<NativePeerQrSurface> weak(this);
    if(state_->wave)NativeQrSurfaceEffects(*this).updateWave(Field::crl::now());if(weak){animate();update();}
}
NativePeerQrAppearance NativePeerQrSurface::appearance()const{return state_->appearance;}
NativePeerQrColors NativePeerQrSurface::displayColors()const{const auto& colors=state_->shownColors;return {colors.ink,colors.foreground,colors.control,colors.glass};}
QStringList NativePeerQrSurface::fittedLines()const{return state_->content.username.lines;}
QRect NativePeerQrSurface::cardGeometry()const{return state_->geometry;}
void NativePeerQrSurface::refreshCard(){
    using namespace native_peer_qr_source::Ui;
    if(state_->geometry.isEmpty()){state_->content={};state_->layout={};return;}
    state_->ratio=native_peer_qr_device_ratio(devicePixelRatioF());
    state_->layout=ComputeCardLayout(state_->geometry.width(),!state_->label.isEmpty());
    state_->content=PrepareCardContent(state_->layout,state_->link,state_->shownColors.ink,21,7,state_->ratio);
    refreshLabel();
}
void NativePeerQrSurface::refreshLabel(bool animated){
    using namespace native_peer_qr_source::Ui;
    if(state_->geometry.isEmpty())return;
    std::array<QFont,3> fonts;for(int i=0;i<3;++i){fonts[i]=QFont("Open Sans");fonts[i].setPixelSize(std::array{36,30,23}[i]);fonts[i].setWeight(QFont::DemiBold);const auto style=QFontInfo(fonts[i]).styleName();if(fonts[i].bold()&&!style.isEmpty()&&!style.startsWith("Semibold",Qt::CaseInsensitive))fonts[i].setBold(true);}
    const auto previous=state_->content.username;
    state_->content.username=FitUsername(state_->label,state_->geometry.width()-36,state_->layout.band.height(),fonts,13);
    if(!state_->countdown){state_->countdownGlyphs.clear();state_->countdownFont.reset();return;}
    const auto& fitted=state_->content.username;auto base=fonts.back();for(const auto& candidate:fonts)if(candidate==fitted.font){base=candidate;break;}
    if(!state_->countdownFont||state_->countdownFont->operator->()->f!=base){state_->countdownGlyphs.clear();state_->countdownFont.emplace(base);}
    const auto text=fitted.lines.join(QString());const bool sameSize=text.size()==qsizetype(state_->countdownGlyphs.size());state_->countdownGlyphs.resize(text.size());
    const bool animate=animated&&fitted.font==previous.font&&fitted.lines.size()==previous.lines.size();
    for(int i=0;i<text.size();++i){auto& glyph=state_->countdownGlyphs[i];if(!glyph){qr_animated_string_source::Ui::AnimatedString::Options options;options.preserveIndex=true;options.enforceByLetter=true;glyph=std::make_unique<qr_animated_string_source::Ui::AnimatedString>(*state_->countdownFont,[guard=QPointer<NativePeerQrSurface>(this)]{if(guard)guard->update();},options);}glyph->setText(text.mid(i,1),animate&&sameSize);}

}
void NativePeerQrSurface::animate(){if(isVisible()&&((state_->animated&&!state_->link.isEmpty())||state_->wave||((state_->backgroundEnabled||state_->emojiEnabled)&&state_->emoji)||((state_->backgroundEnabled||state_->giftEnabled)&&(state_->gift||state_->giftLeaving)))){if(!state_->timer.isActive())state_->timer.start();}else state_->timer.stop();}
void NativePeerQrSurface::showEvent(QShowEvent* event){QWidget::showEvent(event);if(!state_->started){state_->started=std::max(qint64(1),state_->elapsed.elapsed());state_->fieldShift=0;state_->fieldFrozen=state_->backgroundEnabled?0:state_->started;}animate();}
void NativePeerQrSurface::hideEvent(QHideEvent* event){state_->timer.stop();QWidget::hideEvent(event);}
void NativePeerQrSurface::prepareBackdrop(){
    using namespace native_peer_qr_source::Ui;
    const auto point=state_->placement?state_->placement->first:QPointF(state_->geometry.topLeft());const auto scale=state_->placement?state_->placement->second:1.;
    const auto center=state_->geometry.isEmpty()?QRectF(rect()).center():point+QPointF(state_->geometry.width()*scale/2.,state_->geometry.height()*scale/2.);
    const auto radius=kGradientRadiusToCard*(state_->geometry.isEmpty()?288:state_->geometry.width());
    const auto backingRatio=native_peer_qr_device_ratio(devicePixelRatioF());const auto backingSize=size()*backingRatio;
    if(state_->cleanBackdrop.size()!=backingSize||state_->cleanEdge!=state_->sourceAppearance.edge||state_->cleanCenter!=state_->sourceAppearance.center||state_->cleanAnchor!=center*backingRatio||state_->cleanRadius!=radius*backingRatio){
        state_->cleanEdge=state_->sourceAppearance.edge;state_->cleanCenter=state_->sourceAppearance.center;state_->cleanAnchor=center*backingRatio;state_->cleanRadius=radius*backingRatio;
        state_->cleanBackdrop=ComposeBackground({backingSize,state_->cleanCenter,state_->cleanEdge,state_->cleanAnchor,state_->cleanRadius});
    }
}
void NativePeerQrSurface::paintEvent(QPaintEvent*){
    using namespace native_peer_qr_source::Ui;
    if(state_->ratio!=native_peer_qr_device_ratio(devicePixelRatioF()))refreshCard();
    QPainter painter(this);const auto point=state_->placement?state_->placement->first:QPointF(state_->geometry.topLeft());const auto scale=state_->placement?state_->placement->second:1.;
    const auto center=point+QPointF(state_->layout.size.width()*scale/2.,state_->layout.size.height()*scale/2.);
    prepareBackdrop();
    if(state_->geometry.isEmpty()){painter.drawImage(rect(),state_->cleanBackdrop,state_->cleanBackdrop.rect());return;}
    const auto controls=state_->controls?state_->controls():std::vector<NativeQrControlShape>();
    QPainterPath shown;for(const auto& control:controls)if(!control.fading&&control.opacity>0.)shown.addPath(control.path);
    NativeQrFieldGuard fieldGuard(state_->animated,state_->ratio);NativeQrSurfaceEffects effects(*this);const auto fieldNow=Field::crl::now();
    if(state_->wave)effects.paintWave(painter,fieldNow,shown);else painter.drawImage(rect(),state_->cleanBackdrop,state_->cleanBackdrop.rect());
    {
        NativeQrFieldGuard guard(state_->animated,state_->ratio);
        const auto fieldNow=state_->fieldStarted+state_->elapsed.elapsed();
        if(state_->backgroundEnabled)state_->layer.advance(fieldNow,effects.fieldArgs(fieldNow).elapsed,6.);
        const Field::Ui::PeerQrEmojiPaint args{.falloff={QRectF(rect()),98.},.origin=QRectF(state_->geometry).center()+state_->layer.offset(),.card=QRectF(point,QSizeF(state_->layout.size)*scale),.now=fieldNow,.elapsed=state_->animated?state_->elapsed.elapsed():0,.paused=!state_->animated};
        painter.save();native_peer_qr_source::PainterHighQualityEnabler hq(painter);
        QPainterPath clip;clip.addRoundedRect(QRectF(rect()),8,8);
        const auto inner=QRectF(rect()).adjusted(8,8,-8,-8);
        if(!shown.isEmpty()&&inner.contains(shown.boundingRect()))clip.addPath(shown);
        else if(!shown.isEmpty()){QPainterPath outside;outside.addRect(QRectF(rect()));outside.addPath(shown);painter.setClipPath(outside,Qt::IntersectClip);}
        painter.setClipPath(clip,Qt::IntersectClip);
        if(state_->emoji)effects.paintField(painter,fieldNow,shown);
        if(state_->giftLeaving)effects.paintGift(painter,state_->giftLeaving.get(),fieldNow,true,shown);
        if(state_->gift)effects.paintGift(painter,state_->gift.get(),fieldNow,false,shown);
        painter.restore();
    }
    if(state_->emoji||state_->gift||state_->giftLeaving||state_->wave){
        native_peer_qr_source::PainterHighQualityEnabler hq(painter);
        const auto tint=state_->shownColors.control.alphaF();
        for(const auto& control:controls)if(control.fading&&control.opacity>0.&&!control.path.isEmpty()){
            const auto opacity=std::clamp(control.opacity,0.,1.);const auto alpha=opacity*(1.-tint)/(1.-opacity*tint);
            painter.save();painter.setClipPath(control.path,Qt::IntersectClip);
            if(!shown.isEmpty()){QPainterPath outside;outside.addRect(control.path.boundingRect());outside.addPath(shown);painter.setClipPath(outside,Qt::IntersectClip);}
            painter.setOpacity(alpha);effects.paintClean(painter,fieldNow,control.path.boundingRect().toAlignedRect(),{control.path.boundingRect().toAlignedRect()});painter.restore();
        }
    }
    painter.translate(point);if(scale!=1.)painter.setRenderHint(QPainter::SmoothPixmapTransform);painter.scale(scale,scale);
    const auto now=state_->elapsed.elapsed();
    auto frame=state_->animated?ComputeCardFrame(std::max<qint64>(0,now-state_->started),state_->layout.logo.width()/2.):CardFrame();
    if(state_->animated&&state_->swap){
        if(now-state_->swap->startedAt>=kSwapDuration)state_->swap.reset();
        else{frame.bloom=1.;frame.swap=&*state_->swap;frame.swapElapsed=now-state_->swap->startedAt;}
    }
    const auto bounce=(state_->animated&&state_->bounceStarted?PeerQrBounceScale(double(now-state_->bounceStarted)/kBounceDuration):1.)*(state_->animated?DipScale(state_->dipStarted,fieldNow):1.);
    if(bounce!=1.){const auto center=QRectF(QPointF(),QSizeF(state_->layout.size)).center();painter.translate(center);painter.scale(bounce,bounce);painter.translate(-center);}
    PaintCard(painter,state_->layout,state_->content,frame,!state_->countdown);
    if(state_->countdown&&state_->countdownFont&&!state_->content.username.lines.isEmpty()){
        const auto& fit=state_->content.username;const auto& font=*state_->countdownFont;const auto factor=double(fit.font.pixelSize())/font->f.pixelSize();const QFontMetricsF metrics(fit.font);const auto& band=state_->layout.band;auto top=band.y()+(band.height()-fit.lines.size()*metrics.height())/2.;int index=0;
        painter.save();painter.setClipRect(band,Qt::IntersectClip);for(const auto& line:fit.lines){const auto left=band.x()+(band.width()-metrics.horizontalAdvance(line))/2.;for(int i=0;i<line.size();++i){auto& glyph=state_->countdownGlyphs[index++];if(!state_->animated)glyph->finishAnimating();painter.save();painter.translate(left+metrics.horizontalAdvance(line.left(i)),top+metrics.ascent()-font->ascent*factor);painter.scale(factor,factor);glyph->draw(painter,0,0,state_->content.ink);painter.restore();}top+=metrics.height();}painter.restore();
    }

}
QImage NativePeerQrSurface::exportImage()const{
    const auto render=prepareExportImage();return render?render():QImage();
}
std::function<QImage()> NativePeerQrSurface::prepareExportImage()const{
    using namespace native_peer_qr_source::Ui;
    if(state_->link.isEmpty()||::desktop_assets::native_peer_qr_matrix(state_->link).size<=0)return {};
    if(state_->geometry.isEmpty()){const auto image=native_peer_qr_export_image({state_->link,state_->label,state_->appearance,4,false});return [image]{return image;};}
    const auto layout=ComputeCardLayout(1152,!state_->label.isEmpty());auto fit=state_->content.username;
    for(int pixels=fit.font.pixelSize()*4;;--pixels){fit.font.setPixelSize(pixels);if(LinesFit(fit.lines,QFontMetricsF(fit.font),1008,layout.band.height())||pixels<=1)break;}
    PeerQrImageArgs args;args.appearance={.edge=state_->appearance.edge,.center=state_->appearance.center};args.colors=ComputePeerQrColors(args.appearance);args.link=state_->link;args.usernameFont=fit.font;args.usernameLines=fit.lines;args.cardWidth=1152;args.margin=204;args.shadowRadius=84;args.shadowShift=28;NativeQrFieldGuard guard(false,state_->ratio);nativeQrRestArgs(args,state_->appearance.emoji.isEmpty()?nullptr:state_->emoji.get(),state_->gift.get(),4.,state_->layer.offset());return [args=std::move(args)]{return RenderPeerQrImage(args);};
}

NativeOwnQrLinkController::NativeOwnQrLinkController(QObject* parent):QObject(parent),timer_(this){
    timer_.setObjectName("ownQrLinkExpiryTimer");timer_.setSingleShot(true);connect(&timer_,&QTimer::timeout,this,[this]{poll();});
}
qint64 NativeOwnQrLinkController::now()const{return nowMilliseconds?nowMilliseconds():QDateTime::currentMSecsSinceEpoch();}
bool NativeOwnQrLinkController::current(){
    if(invalidated_)return false;
    if(contextValid&&!contextValid()){invalidated_=true;contact_=false;pendingTicket_=0;++serial_;timer_.stop();return false;}return true;
}
void NativeOwnQrLinkController::publish(NativeOwnQrLink value){
    if(value_.kind==value.kind&&value_.link==value.link&&value_.label==value.label&&value_.error==value.error&&value_.expires==value.expires&&value_.epoch==value.epoch&&value_.pending==value.pending)return;
    value_=std::move(value);const auto callback=changed;const auto snapshot=value_;if(callback)callback(snapshot);
}
void NativeOwnQrLinkController::schedule(){const auto milliseconds=now();timer_.start(int(1000-((milliseconds%1000+1000)%1000)));}
void NativeOwnQrLinkController::updateInput(NativeOwnQrInput input){
    if(!current())return;input_=std::move(input);
    const bool username=!input_.username.isEmpty();
    const bool phone=input_.phonePrivacy&&input_.addedByPhonePrivacy&&!input_.phone.isEmpty()&&!(*input_.phonePrivacy==NativeQrPrivacy::Nobody&&*input_.addedByPhonePrivacy!=NativeQrPrivacy::Everyone);
    if(username||phone){
        const auto kind=username?NativeOwnQrLinkKind::Username:NativeOwnQrLinkKind::Phone;const auto link=username?input_.usernameLink:input_.phoneLink;const auto label=username?input_.username.toUpper():input_.phoneLabel;
        contact_=false;failed_=false;pendingTicket_=0;timer_.stop();
        const bool different=value_.kind!=kind||value_.link!=link||value_.expires!=0||value_.pending;if(different)++serial_;
        publish({kind,link,label,link.isEmpty()?QStringLiteral("QR link unavailable"):QString(),0,serial_,false});return;
    }
    if(!contact_){contact_=true;failed_=false;request();}
}
void NativeOwnQrLinkController::request(){
    if(!current()||!contact_||pendingTicket_||failed_)return;timer_.stop();const auto ticket=++serial_;pendingTicket_=ticket;QPointer<NativeOwnQrLinkController> guard(this);publish({NativeOwnQrLinkKind::Contact,{},{},{},0,ticket,true});
    if(!guard||!current()||pendingTicket_!=ticket)return;const auto callback=requestContact;if(callback)callback(ticket);else fail(ticket,"QR link unavailable");
}
void NativeOwnQrLinkController::complete(quint64 ticket,QString link,qint64 expires){
    if(!current()||!contact_||!pendingTicket_||pendingTicket_!=ticket)return;
    const auto remaining=expires-now()/1000;if(link.isEmpty()||remaining<=0){fail(ticket,"QR link unavailable");return;}
    pendingTicket_=0;schedule();publish({NativeOwnQrLinkKind::Contact,std::move(link),QString("%1:%2").arg(remaining/60).arg(remaining%60,2,10,QChar('0')),{},expires,ticket,false});
}
void NativeOwnQrLinkController::fail(quint64 ticket,QString error){
    if(!current()||!contact_||!pendingTicket_||pendingTicket_!=ticket)return;pendingTicket_=0;failed_=true;timer_.stop();publish({NativeOwnQrLinkKind::Contact,{},{},std::move(error),0,ticket,false});
}
void NativeOwnQrLinkController::poll(){
    if(!current()||!contact_||pendingTicket_||failed_||value_.link.isEmpty())return;const auto remaining=std::max<qint64>(0,value_.expires-now()/1000);
    if(!remaining){request();return;}auto state=value_;state.label=QString("%1:%2").arg(remaining/60).arg(remaining%60,2,10,QChar('0'));schedule();publish(std::move(state));
}

NativeFreeQrController::NativeFreeQrController(QObject* parent):QObject(parent),timer_(this){
    elapsed_.start();timer_.setObjectName("freeQrExpiryTimer");timer_.setSingleShot(true);timer_.setTimerType(Qt::PreciseTimer);connect(&timer_,&QTimer::timeout,this,[this]{poll();});
}
qint64 NativeFreeQrController::utc()const{return nowMilliseconds?nowMilliseconds():QDateTime::currentMSecsSinceEpoch();}
qint64 NativeFreeQrController::monotonic()const{return monotonicMilliseconds?monotonicMilliseconds():elapsed_.elapsed();}
bool NativeFreeQrController::current(){
    if(invalidated_)return false;
    if(contextValid&&!contextValid()){invalidated_=true;dropPending();timer_.stop();return false;}return true;
}
void NativeFreeQrController::dropPending(){++value_.generation;++value_.menuGeneration;value_.requesting.reset();}
void NativeFreeQrController::fee(){value_.mode=NativeFreeQrMode::Fee;value_.link=plain_.link;value_.expires=0;value_.arrival=0;value_.deadline=0;timer_.stop();}
void NativeFreeQrController::publish(){const auto callback=changed;const auto snapshot=value_;if(callback)callback(snapshot);}
void NativeFreeQrController::notify(QString text){const auto callback=notice;if(callback&&!text.isEmpty())callback(std::move(text));}
void NativeFreeQrController::schedule(){timer_.start(int(std::clamp<qint64>(value_.deadline-monotonic(),0,std::numeric_limits<int>::max())));}
void NativeFreeQrController::setPlain(NativeOwnQrLink plain){
    if(!current())return;
    if(plain_.expires!=plain.expires)plainDeadline_=plain.expires?monotonic()+plain.expires*1000-utc():0;
    plain_=std::move(plain);const bool only=plain_.kind==NativeOwnQrLinkKind::Contact;
    if(value_.temporaryOnly!=only){value_.temporaryOnly=only;++value_.menuGeneration;if(only){if(value_.requesting==NativeFreeQrRequest::Permanent||value_.requesting==NativeFreeQrRequest::ResetPermanent)dropPending();if(value_.mode==NativeFreeQrMode::Permanent)fee();}}
    if(value_.mode==NativeFreeQrMode::Fee)value_.link=plain_.link;
    publish();
}
void NativeFreeQrController::setPrice(int price){
    if(!current())return;value_.price=price;
    if(price<=0){dropPending();fee();}publish();
}
void NativeFreeQrController::request(NativeFreeQrRequest what){
    if(!current()||value_.requesting||value_.price<=0)return;
    const bool permanent=what==NativeFreeQrRequest::Permanent||what==NativeFreeQrRequest::ResetPermanent;
    if(permanent&&value_.temporaryOnly)return;
    ++value_.menuGeneration;const auto ticket=++value_.generation;value_.requesting=what;
    QPointer<NativeFreeQrController> guard(this);publish();if(!guard||!current()||value_.generation!=ticket||!value_.requesting)return;
    const auto callback=requestCode;if(callback)callback(ticket,what);else fail(ticket,"QR link unavailable");
}
void NativeFreeQrController::complete(quint64 ticket,QString link,qint64 expires){
    if(!current()||value_.generation!=ticket||!value_.requesting)return;
    const auto what=*value_.requesting;const bool temporary=what==NativeFreeQrRequest::Temporary||what==NativeFreeQrRequest::ResetTemporary;
    value_.requesting.reset();if(!temporary&&value_.temporaryOnly){publish();return;}
    QString message;
    if(link.isEmpty()||(temporary&&expires<=utc()/1000)){
        if(what==NativeFreeQrRequest::ResetTemporary||what==NativeFreeQrRequest::ResetPermanent){dropPending();fee();}message="QR link unavailable";
    }else{
        value_.mode=temporary?NativeFreeQrMode::Temporary:NativeFreeQrMode::Permanent;value_.link=std::move(link);value_.expires=temporary?expires:0;
        if(temporary){value_.arrival=monotonic();value_.deadline=value_.arrival+expires*1000-utc();schedule();message="expires";}else{timer_.stop();value_.arrival=0;value_.deadline=0;message=what==NativeFreeQrRequest::ResetPermanent?"reset":"permanent";}
    }
    QPointer<NativeFreeQrController> guard(this);publish();if(guard)notify(std::move(message));
}
void NativeFreeQrController::fail(quint64 ticket,QString error){
    if(!current()||value_.generation!=ticket||!value_.requesting)return;
    value_.requesting.reset();QPointer<NativeFreeQrController> guard(this);publish();if(guard)notify(std::move(error));
}
void NativeFreeQrController::restore(){if(!current())return;dropPending();fee();QPointer<NativeFreeQrController> guard(this);publish();if(guard)notify("restored");}
void NativeFreeQrController::poll(){
    if(!current()||value_.mode!=NativeFreeQrMode::Temporary)return;
    if(value_.deadline>monotonic()){schedule();return;}dropPending();fee();QPointer<NativeFreeQrController> guard(this);publish();if(guard)notify("expired");
}
void NativeFreeQrController::clockChanged(){
    if(!current())return;plainDeadline_=plain_.expires?monotonic()+plain_.expires*1000-utc():0;
    if(value_.mode==NativeFreeQrMode::Temporary){value_.deadline=monotonic()+value_.expires*1000-utc();schedule();publish();}
}
bool NativeFreeQrController::imageUsable()const{
    if(invalidated_||(contextValid&&!contextValid())||value_.requesting||value_.link.isEmpty())return false;
    const auto expires=value_.mode==NativeFreeQrMode::Temporary?value_.expires:value_.mode==NativeFreeQrMode::Fee?plain_.expires:0;
    const auto deadline=value_.mode==NativeFreeQrMode::Temporary?value_.deadline:plainDeadline_;
    return !expires||deadline-monotonic()>3000;
}



namespace peer_qr_pill_source {
using float64=double;using uint32=quint32;
struct Range {double from=0.,till=0.;};
constexpr auto kEdgeCrest=0.25,kEdgeJitter=0.2,kEdgeDrift=3.;
constexpr auto kEdgeMagnitude=Range{0.85,1.15};
using native_peer_qr_source::Ui::PeerQrHash;
[[nodiscard]] float64 EdgeRandom(uint32 seed, int node, int salt) {
	return PeerQrHash(seed + uint32(2 * node + salt) * 0x9E3779B9U)
		/ 4294967296.;
}
[[nodiscard]] float64 EdgeOffset(
		float64 y,
		float64 height,
		float64 depth,
		float64 seconds,
		uint32 seed) {
	if (depth <= 0.) {
		return 0.;
	}
	const auto step = kEdgeCrest * height / 2.;
	const auto u = y / step + kEdgeDrift * seconds;
	const auto position = [&](int node) {
		return node + kEdgeJitter * (2. * EdgeRandom(seed, node, 0) - 1.);
	};
	const auto value = [&](int node) {
		const auto &magnitude = kEdgeMagnitude;
		return ((node & 1) ? 1. : -1.)
			* (magnitude.from
				+ (magnitude.till - magnitude.from)
					* EdgeRandom(seed, node, 1));
	};
	auto node = int(std::floor(u));
	if (position(node) > u) {
		--node;
	} else if (position(node + 1) <= u) {
		++node;
	}
	const auto from = position(node);
	const auto progress = (u - from) / (position(node + 1) - from);
	const auto smooth = (1. - std::cos(progress * M_PI)) / 2.;
	const auto left = value(node);
	return (left + (value(node + 1) - left) * smooth) * depth / 2.;
}
QImage CrossedStar(QColor color,int ratio){
    constexpr int box=14,side=11;QImage image(QSize(box,box)*ratio,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(ratio);image.fill(Qt::transparent);QPainter painter(&image);
    ::desktop_assets::native_icon("peer_qr_fee_star",side,color).paint(&painter,QRect((box-side)/2,(box-side)/2,side,side));
    painter.setRenderHint(QPainter::Antialiasing);const auto from=QPointF(.28,.5-.21)*box,till=QPointF(.74,.5+.25)*box;
    painter.setCompositionMode(QPainter::CompositionMode_Clear);painter.setPen(QPen(Qt::black,(.095+2*.065)*box,Qt::SolidLine,Qt::RoundCap));painter.drawLine(from,till);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);painter.setPen(QPen(color,.095*box,Qt::SolidLine,Qt::RoundCap));painter.drawLine(from,till);return image;
}
}

namespace peer_qr_pill_full_source {
using float64=double;using uint32=quint32;
using native_peer_qr_source::operator""_q;
template<class T>using not_null=T;template<class T>using Fn=std::function<T>;
namespace ranges {template<class R,class P>auto remove_if(R& value,P predicate){return std::ranges::remove_if(value,predicate).begin();}}
namespace crl {using time=qint64;time now(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}}
namespace anim {using native_peer_qr_source::anim::easeOutCubic;}
namespace base {
int SafeRound(double value){return qRound(value);}
template<class T>T RandomValue(){return T(QRandomGenerator::global()->generate());}
template<class T>class unique_qptr {
public:explicit unique_qptr(T* value):value_(value){}~unique_qptr(){if(value_)delete value_;}T* operator->()const{return value_;}T* get()const{return value_;}private:QPointer<T>value_;
};
template<class T>unique_qptr<T> make_unique_q(QWidget* parent){return unique_qptr<T>(new T(parent));}
class Timer {
public:explicit Timer(Fn<void()> callback){timer_.setSingleShot(true);timer_.setTimerType(Qt::PreciseTimer);QObject::connect(&timer_,&QTimer::timeout,&timer_,[callback=std::move(callback)]{callback();});}
void cancel(){timer_.stop();}void callOnce(qint64 delay){timer_.start(int(std::clamp<qint64>(delay,0,std::numeric_limits<int>::max())));}
private:QTimer timer_;
};
}
namespace style {
using font=qr_animated_string_source::style::font;inline thread_local int ratio=1;int DevicePixelRatio(){return ratio;}
struct Icon {
int width()const{return 11;}int height()const{return 11;}
QSize size()const{return {11,11};}
QImage instance(QColor color)const{return ::desktop_assets::native_icon("peer_qr_fee_star",11,color).pixmap(QSize(11,11),ratio).toImage();}
};
}
namespace st {
constexpr int peerQrCardWidth=288,peerQrPillHeight=26,peerQrPillStarBox=14,peerQrPillStarSkip=2,peerQrCardSkip=20,lineWidth=1;
const QMargins peerQrPillPadding{10,0,13,0};const style::Icon peerQrPillStar;
constexpr int peerQrPillTextStyle=0,peerQrPillStarEmoji=0;
const style::font& PillFont(){static const auto value=[] {QFont font("Open Sans");font.setPixelSize(13);return style::font(font);}();return value;}
}
constexpr int lt_time=0,lt_emoji=1,lt_amount=2;
namespace Lang {QString FormatCountDecimal(qint64 value){return QLocale().toString(value);}}
namespace tr {
constexpr int now=0;
QString marked(QString value){return value;}
QString lng_no_paid_token_pill_temporary(int,int,const QString& value){return QString("Free \u00b7 Expires in ")+value;}
QString lng_no_paid_token_pill_permanent(int){return QString("Free \u00b7 No time limit");}
QString lng_no_paid_token_pill_remove_fee(int,int,const QString& emoji,int,const QString& amount,QString(*)(QString)){return "Remove "+emoji+" "+amount+" fee";}
}
namespace Ui {
using PeerQrColors=NativePeerQrColors;using native_peer_qr_source::Ui::PeerQrHash;using native_peer_qr_source::Ui::PeerQrBounceScale;
using PainterHighQualityEnabler=native_peer_qr_source::PainterHighQualityEnabler;
using AnimatedString=qr_animated_string_source::Ui::AnimatedString;
using AbstractButton=QPushButton;
class ParticlesRandom {
public:int index(int count){return count?int(QRandomGenerator::global()->generate()%uint32(count)):0;}double value(){return QRandomGenerator::global()->generate()/4294967296.;}double value(double from,double till){return from+value()*(till-from);}
};
namespace Text {
QString IconEmoji(const int*,QString fallback){return fallback;}
struct DrawArgs {QPoint position;int availableWidth=0;};
class String {
public:
void setMarkedText(int,QString text){text_=std::move(text);}
QString toString()const{return text_;}
int maxWidth()const{const auto at=text_.indexOf(QChar(0x2b50));const QFontMetricsF metrics(st::PillFont()->f);return int(std::ceil(at<0?metrics.horizontalAdvance(text_):metrics.horizontalAdvance(text_.left(at))+12+metrics.horizontalAdvance(text_.mid(at+1))));}
void draw(QPainter& painter,const DrawArgs& args)const{
const auto& font=st::PillFont();painter.setFont(font);const auto at=text_.indexOf(QChar(0x2b50));const double baseline=args.position.y()+font->ascent;
if(at<0){painter.drawText(QPointF(args.position.x(),baseline),text_);return;}const auto prefix=text_.left(at);painter.drawText(QPointF(args.position.x(),baseline),prefix);const auto x=args.position.x()+QFontMetricsF(font->f).horizontalAdvance(prefix);painter.drawImage(QPointF(x+1,args.position.y()+5),st::peerQrPillStar.instance(painter.pen().color()));painter.drawText(QPointF(x+12,baseline),text_.mid(at+1));
}
private:QString text_;
};
}
namespace Animations {
class Basic {
public:explicit Basic(Fn<bool(crl::time)> callback):callback_(std::move(callback)){timer_.setInterval(16);timer_.setTimerType(Qt::PreciseTimer);QObject::connect(&timer_,&QTimer::timeout,&timer_,[this]{if(!callback_(crl::now()))timer_.stop();});}
void start(){timer_.start();}void stop(){timer_.stop();}bool animating()const{return timer_.isActive();}
private:QTimer timer_;Fn<bool(crl::time)>callback_;
};
}
class RpWidget {
public:explicit RpWidget(QWidget* owner):_owner(owner){}virtual ~RpWidget()=default;
QWidget* parentWidget()const{return _owner->parentWidget();}int width()const{return _owner->width();}QPoint pos()const{return _owner->pos();}
void setAttribute(Qt::WidgetAttribute attribute){_owner->setAttribute(attribute);}
void setVisible(bool value){_owner->setVisible(value);}void setGeometry(int x,int y,int w,int h){_owner->setGeometry(x,y,w,h);}
void update(){_owner->update();}void update(const QRect& rect){_owner->update(rect);}
protected:virtual void paintEvent(QPaintEvent*){}QWidget* _owner;
};
class PeerQrPill final : public RpWidget {
public:
	PeerQrPill(not_null<QWidget*> parent, PeerQrColors colors,QWidget* owner);
	~PeerQrPill();

	void setColors(PeerQrColors colors);
	void setPillPosition(int centerX, int top);
	void showFee(int amount);
	void showTemporary(crl::time arrival, crl::time deadline);
	void setDeadline(crl::time deadline);
	void showPermanent();
	void hidePill();

	[[nodiscard]] QRect pillGeometry() const;
	[[nodiscard]] QPainterPath pillPath() const;
	QPushButton* button()const{return _button.get();}
	void paintOwned(QPaintEvent* event){paintEvent(event);}
	void setDisabled(bool value){_disabled=value;if(value)_freeText.finishAnimating();checkAnimation();update();}
	bool disabled()const{return _disabled;}
	QString label()const{return stateText();}

protected:
	void paintEvent(QPaintEvent *e) override;

private:
	enum class Mode { Hidden, Fee, Temporary, Permanent };
	enum class Transition { None, Sweep, Refill, Retext, Shatter };
	struct Particle;
	struct Frame;

	[[nodiscard]] Frame computeFrame(crl::time now) const;
	[[nodiscard]] crl::time frameTime() const;
	[[nodiscard]] float64 targetWidth() const;
	[[nodiscard]] float64 edgeAt(const Frame &frame, float64 y) const;
	[[nodiscard]] float64 targetFill(crl::time now) const;
	[[nodiscard]] QString stateText() const;
	[[nodiscard]] Transition freeTransition() const;
	void startTransition(Transition transition, crl::time now);
	void stateChanged();
	void checkAnimation();
	[[nodiscard]] bool animationNeeded(crl::time now) const;
	[[nodiscard]] bool animationCallback(crl::time now);
	void tick();
	void refreshCountdown(crl::time now);
	void refreshButton(const Frame &frame);
	void updatePill();
	void updateDirty(const Frame &frame);

	void emitParticles(const Frame &frame, float64 seconds, crl::time now);
	void spawnFill(const Frame &frame, float64 x, crl::time now);
	void spawnEmber(const Frame &frame, crl::time now);
	void spawnShatter(const Frame &frame, crl::time now);
	void stepParticles(const Frame &frame, float64 seconds, crl::time now);

	void paintPill(QPainter &p, const Frame &frame) const;
	void paintParticles(QPainter &p, crl::time now) const;

	bool _disabled=false;
	PeerQrColors _colors;
	QImage _crossedInk;
	QImage _crossedForeground;
	base::unique_qptr<AbstractButton> _button;
	AnimatedString _freeText;
	Text::String _feeText;
	std::vector<Particle> _particles;
	ParticlesRandom _random;
	Animations::Basic _animation;
	base::Timer _timer;
	QRect _dirty;
	crl::time _transitionStartedAt = 0;
	crl::time _arrival = 0;
	crl::time _deadline = 0;
	crl::time _lastStep = 0;
	float64 _widthFrom = 0.;
	float64 _fillFrom = 0.;
	float64 _fillCarry = 0.;
	float64 _emberCarry = 0.;
	uint32 _edgeSeed = 0;
	int _centerX = 0;
	int _seconds = -1;
	Mode _mode = Mode::Hidden;
	Transition _transition = Transition::None;

};


namespace {

struct Range {
	float64 from = 0.;
	float64 till = 0.;
};

struct LifeRange {
	crl::time from = 0;
	crl::time till = 0;
};

constexpr auto kDemoCardWidth = 242.;
constexpr auto kFillDuration = crl::time(340);
constexpr auto kBounceDuration = crl::time(320);
constexpr auto kShatterFillFade = crl::time(60);
constexpr auto kShatterTextFade = crl::time(80);
constexpr auto kMaxStep = crl::time(33);
constexpr auto kFillOpacity = 0.97;
constexpr auto kFeeDim = 1.25;
constexpr auto kSlashFromX = 0.28;
constexpr auto kSlashFromY = -0.21;
constexpr auto kSlashTillX = 0.74;
constexpr auto kSlashTillY = 0.25;
constexpr auto kSlashWidth = 0.095;
constexpr auto kSlashGap = 0.065;
constexpr auto kEdgeDepth = 0.1;
constexpr auto kEdgeCrest = 0.25;
constexpr auto kEdgeJitter = 0.2;
constexpr auto kEdgeMagnitude = Range{ 0.85, 1.15 };
constexpr auto kEdgeDrift = 3.;
constexpr auto kEdgeSamples = 32;
constexpr auto kDustSize = Range{ 1.4, 3. };
constexpr auto kSparkSize = Range{ 0.7, 1.4 };
constexpr auto kChunkSize = Range{ 3., 4.5 };
constexpr auto kHaloScale = 3.;
constexpr auto kHaloAlpha = 0.2;
constexpr auto kFillBurst = 24;
constexpr auto kFillBurstShare = 0.4;
constexpr auto kFillRate = 260.;
constexpr auto kFillDustShare = 0.65;
constexpr auto kFillSparkShare = 0.25;
constexpr auto kFillVelocityX = Range{ -30., 50. };
constexpr auto kFillVelocityY = Range{ 50., 150. };
constexpr auto kFillLife = LifeRange{ crl::time(300), crl::time(500) };
constexpr auto kFillDrag = 3.;
constexpr auto kFillLift = 20.;
constexpr auto kFillCeiling = 40.;
constexpr auto kEmberRate = 32.;
constexpr auto kEmberEdgeShare = 0.25;
constexpr auto kEmberEdgeBand = 3.;
constexpr auto kEmberFeed = 10.;
constexpr auto kEmberInset = 1.5;
constexpr auto kEmberSize = Range{ 1.1, 1.7 };
constexpr auto kEmberHaloShare = 0.2;
constexpr auto kEmberDriftX = Range{ 4., 10. };
constexpr auto kEmberDriftY = Range{ -2., 2. };
constexpr auto kEmberSpeedX = Range{ 27., 54. };
constexpr auto kEmberSpeedY = Range{ 14., 35. };
constexpr auto kEmberResponse = 6.;
constexpr auto kEmberReach = 60.;
constexpr auto kEmberLife = LifeRange{ crl::time(1600), crl::time(2800) };
constexpr auto kCeiling = 48.;
constexpr auto kShatterCount = 260;
constexpr auto kShatterGrid = 3.;
constexpr auto kShatterSpeed = Range{ 60., 200. };
constexpr auto kShatterRise = Range{ 40., 120. };
constexpr auto kShatterSparkShare = 0.15;
constexpr auto kShatterLife = LifeRange{ crl::time(350), crl::time(650) };
constexpr auto kShatterDrag = 2.4;
constexpr auto kShatterGravity = 60.;
constexpr auto kShatterGravityDelay = crl::time(120);
constexpr auto kCeilingSoftness = 12.;
constexpr auto kMaxParticles = 400;

[[nodiscard]] float64 Dp(float64 value) {
	return value * st::peerQrCardWidth / kDemoCardWidth;
}

[[nodiscard]] int ExtendAbove() {
	return int(std::ceil(Dp(kCeiling)));
}

[[nodiscard]] float64 RandomIn(ParticlesRandom &random, Range range) {
	return random.value(range.from, range.till);
}

[[nodiscard]] crl::time RandomIn(ParticlesRandom &random, LifeRange range) {
	return range.from + crl::time(random.value() * (range.till - range.from));
}

[[nodiscard]] int CountdownSeconds(crl::time left) {
	return int(std::max(left + 999, crl::time(0)) / 1000);
}

[[nodiscard]] QString CountdownText(int seconds) {
	return tr::lng_no_paid_token_pill_temporary(
		tr::now,
		lt_time,
		u"%1:%2"_q.arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0')));
}

[[nodiscard]] QRectF ScaledRect(const QRectF &rect, float64 scale) {
	const auto size = rect.size() * scale;
	return QRectF(
		rect.center() - QPointF(size.width(), size.height()) / 2.,
		size);
}

[[nodiscard]] bool InsidePill(const QRectF &pill, QPointF point) {
	const auto radius = pill.height() / 2.;
	const auto center = QPointF(
		std::max(
			pill.x() + radius,
			std::min(point.x(), pill.x() + pill.width() - radius)),
		pill.y() + radius);
	const auto delta = point - center;
	return QPointF::dotProduct(delta, delta) <= radius * radius;
}

[[nodiscard]] float64 Falloff(QPointF position, QPointF origin, float64 fade) {
	if (fade <= 0.) {
		return 1.;
	}
	const auto delta = position - origin;
	return std::clamp(
		1. - std::hypot(delta.x(), delta.y()) / fade,
		0.,
		1.);
}

[[nodiscard]] float64 CeilingFactor(float64 y, float64 ceiling) {
	return std::clamp((y - ceiling) / Dp(kCeilingSoftness), 0., 1.);
}

[[nodiscard]] float64 EdgeRandom(uint32 seed, int node, int salt) {
	return PeerQrHash(seed + uint32(2 * node + salt) * 0x9E3779B9U)
		/ 4294967296.;
}

[[nodiscard]] float64 EdgeOffset(
		float64 y,
		float64 height,
		float64 depth,
		float64 seconds,
		uint32 seed) {
	if (depth <= 0.) {
		return 0.;
	}
	const auto step = kEdgeCrest * height / 2.;
	const auto u = y / step + kEdgeDrift * seconds;
	const auto position = [&](int node) {
		return node + kEdgeJitter * (2. * EdgeRandom(seed, node, 0) - 1.);
	};
	const auto value = [&](int node) {
		const auto &magnitude = kEdgeMagnitude;
		return ((node & 1) ? 1. : -1.)
			* (magnitude.from
				+ (magnitude.till - magnitude.from)
					* EdgeRandom(seed, node, 1));
	};
	auto node = int(std::floor(u));
	if (position(node) > u) {
		--node;
	} else if (position(node + 1) <= u) {
		++node;
	}
	const auto from = position(node);
	const auto progress = (u - from) / (position(node + 1) - from);
	const auto smooth = (1. - std::cos(progress * M_PI)) / 2.;
	const auto left = value(node);
	return (left + (value(node + 1) - left) * smooth) * depth / 2.;
}

[[nodiscard]] QImage PrepareCrossedStar(const QColor &color) {
	const auto ratio = style::DevicePixelRatio();
	const auto box = st::peerQrPillStarBox;
	const auto &star = st::peerQrPillStar;
	auto result = QImage(
		QSize(box, box) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	p.drawImage(
		QPoint((box - star.width()) / 2, (box - star.height()) / 2),
		star.instance(color));
	auto hq = PainterHighQualityEnabler(p);
	const auto from = QPointF(kSlashFromX, 0.5 + kSlashFromY) * box;
	const auto till = QPointF(kSlashTillX, 0.5 + kSlashTillY) * box;
	p.setCompositionMode(QPainter::CompositionMode_Clear);
	p.setPen(QPen(
		Qt::black,
		(kSlashWidth + 2. * kSlashGap) * box,
		Qt::SolidLine,
		Qt::RoundCap));
	p.drawLine(from, till);
	p.setCompositionMode(QPainter::CompositionMode_SourceOver);
	p.setPen(QPen(color, kSlashWidth * box, Qt::SolidLine, Qt::RoundCap));
	p.drawLine(from, till);
	p.end();
	return result;
}

} // namespace

struct PeerQrPill::Particle {
	QPointF position;
	QPointF velocity;
	QPointF release;
	QPointF origin;
	float64 lift = 0.;
	float64 drag = 0.;
	float64 gravity = 0.;
	float64 radius = 0.;
	float64 ceiling = 0.;
	float64 fade = 0.;
	float64 reach = 0.;
	float64 response = 0.;
	float64 halo = 0.;
	crl::time born = 0;
	crl::time life = 0;
	crl::time gravityAfter = 0;
	bool confined = false;
};

struct PeerQrPill::Frame {
	QRectF pill;
	float64 edge = 0.;
	float64 edgeDepth = 0.;
	float64 edgeSeconds = 0.;
	float64 fill = 0.;
	float64 fillAlpha = 1.;
	float64 feeAlpha = 0.;
	float64 freeAlpha = 0.;
	float64 glassAlpha = 0.;
	float64 scale = 1.;
	bool feeClipped = false;
};

PeerQrPill::PeerQrPill(not_null<QWidget*> parent, PeerQrColors colors,QWidget* owner)
: RpWidget(owner)
, _colors(std::move(colors))
, _crossedInk(PrepareCrossedStar(_colors.ink))
, _crossedForeground(PrepareCrossedStar(_colors.foreground))
, _button(base::make_unique_q<AbstractButton>(parent))
, _freeText(st::PillFont(), [=] { updatePill(); })
, _animation([=](crl::time now) { return animationCallback(now); })
, _timer([=] { tick(); }) {
	setAttribute(Qt::WA_TransparentForMouseEvents);
	_button->setStyleSheet("QPushButton {background:transparent;color:transparent;border:0;padding:0;min-height:0;}");
	_button->setAutoDefault(false);_button->setFocusPolicy(Qt::StrongFocus);_button->setCursor(Qt::PointingHandCursor);
	stateChanged();
}

PeerQrPill::~PeerQrPill() = default;

void PeerQrPill::setColors(PeerQrColors colors) {
	if (_colors == colors) {
		return;
	}
	_colors = std::move(colors);
	_crossedInk = PrepareCrossedStar(_colors.ink);
	_crossedForeground = PrepareCrossedStar(_colors.foreground);
	update();
}

void PeerQrPill::setPillPosition(int centerX, int top) {
	const auto above = ExtendAbove();
	_centerX = centerX;
	setGeometry(
		0,
		top - above,
		parentWidget()->width(),
		above + st::peerQrPillHeight + st::peerQrCardSkip);
	refreshButton(computeFrame(crl::now()));
}

void PeerQrPill::showFee(int amount) {
	_feeText.setMarkedText(
		st::peerQrPillTextStyle,
		tr::lng_no_paid_token_pill_remove_fee(
			tr::now,
			lt_emoji,
			Text::IconEmoji(
				&st::peerQrPillStarEmoji,
				QString(QChar(0x2B50))),
			lt_amount,
			tr::marked(Lang::FormatCountDecimal(amount)),
			tr::marked));
	if (_mode == Mode::Temporary || _mode == Mode::Permanent) {
		startTransition(Transition::Shatter, crl::now());
	}
	_mode = Mode::Fee;
	stateChanged();
}

void PeerQrPill::showTemporary(crl::time arrival, crl::time deadline) {
	const auto now = crl::now();
	startTransition(freeTransition(), now);
	_mode = Mode::Temporary;
	_arrival = arrival;
	_deadline = deadline;
	_edgeSeed = base::RandomValue<uint32>();
	_seconds = CountdownSeconds(deadline - now);
	_freeText.setText(
		CountdownText(_seconds),
		(_transition == Transition::Refill)
			|| (_transition == Transition::Retext));
	stateChanged();
}

void PeerQrPill::setDeadline(crl::time deadline) {
	if (_deadline == deadline) {
		return;
	}
	_deadline = deadline;
	if (_mode == Mode::Temporary) {
		refreshCountdown(crl::now());
		checkAnimation();
		updatePill();
	}
}

void PeerQrPill::showPermanent() {
	startTransition(freeTransition(), crl::now());
	_mode = Mode::Permanent;
	_freeText.setText(
		tr::lng_no_paid_token_pill_permanent(tr::now),
		(_transition == Transition::Refill)
			|| (_transition == Transition::Retext));
	stateChanged();
}

void PeerQrPill::hidePill() {
	_mode = Mode::Hidden;
	_transition = Transition::None;
	_particles.clear();
	_animation.stop();
	_timer.cancel();
	stateChanged();
}

QRect PeerQrPill::pillGeometry() const {
	return (_mode == Mode::Hidden)
		? QRect()
		: computeFrame(crl::now()).pill.toAlignedRect().translated(pos());
}

QPainterPath PeerQrPill::pillPath() const {
	auto result = QPainterPath();
	if (_mode != Mode::Hidden) {
		const auto frame = computeFrame(frameTime());
		const auto pill = ScaledRect(frame.pill, frame.scale);
		const auto radius = pill.height() / 2.;
		result.addRoundedRect(pill, radius, radius);
	}
	return result;
}


void PeerQrPill::paintEvent(QPaintEvent *e) {
	if (_mode == Mode::Hidden) {
		return;
	}
	const auto now = frameTime();
	const auto frame = computeFrame(now);
	auto p = QPainter(_owner);
	auto hq = PainterHighQualityEnabler(p);
	p.save();
	if (frame.scale != 1.) {
		const auto center = frame.pill.center();
		p.translate(center);
		p.scale(frame.scale, frame.scale);
		p.translate(-center);
	}
	paintPill(p, frame);
	p.restore();
	paintParticles(p, now);
}

PeerQrPill::Frame PeerQrPill::computeFrame(crl::time now) const {
	const auto elapsed = now - _transitionStartedAt;
	const auto progress = (_transition == Transition::None)
		? 1.
		: std::clamp(float64(elapsed) / kFillDuration, 0., 1.);
	const auto eased = anim::easeOutCubic(1., progress);
	const auto width = _widthFrom + (targetWidth() - _widthFrom) * eased;
	auto result = Frame{
		.pill = QRectF(
			std::floor(_centerX - width / 2.),
			ExtendAbove(),
			width,
			st::peerQrPillHeight),
	};
	if (_mode == Mode::Temporary || _mode == Mode::Permanent) {
		const auto target = targetFill(now);
		const auto sweep = (_transition == Transition::Sweep);
		const auto filling = sweep || (_transition == Transition::Refill);
		result.fill = filling
			? (_fillFrom + (target - _fillFrom) * eased)
			: target;
		result.freeAlpha = 1.;
		result.glassAlpha = sweep ? 0. : 1.;
		result.feeAlpha = sweep ? std::max(0., 1. - kFeeDim * eased) : 0.;
		result.feeClipped = sweep;
		if (_mode == Mode::Temporary && !filling) {
			result.edgeDepth = std::max(
				float64(st::lineWidth),
				kEdgeDepth * result.pill.height());
			result.edgeSeconds = (now - _arrival) / 1000.;
		}
		if (filling || (_transition == Transition::Retext)) {
			result.scale = PeerQrBounceScale(
				float64(elapsed) / kBounceDuration);
		}
	} else if (_transition == Transition::Shatter) {
		const auto fade = [&](crl::time duration) {
			return std::max(0., 1. - float64(elapsed) / duration);
		};
		result.fill = _fillFrom;
		result.fillAlpha = fade(kShatterFillFade);
		result.freeAlpha = result.glassAlpha = fade(kShatterTextFade);
		result.feeAlpha = eased;
	} else {
		result.feeAlpha = 1.;
	}
	result.edge = result.pill.x() + result.fill * result.pill.width();
	return result;
}

crl::time PeerQrPill::frameTime() const {
	return _animation.animating() ? _lastStep : crl::now();
}

float64 PeerQrPill::targetWidth() const {
	const auto free = (_mode == Mode::Temporary)
		|| (_mode == Mode::Permanent);
	const auto &padding = st::peerQrPillPadding;
	const auto content = free
		? (st::peerQrPillStarBox
			+ st::peerQrPillStarSkip
			+ _freeText.width())
		: float64(_feeText.maxWidth());
	return padding.left() + content + padding.right();
}

float64 PeerQrPill::edgeAt(const Frame &frame, float64 y) const {
	const auto &pill = frame.pill;
	return frame.edge + EdgeOffset(
		y - pill.y(),
		pill.height(),
		frame.edgeDepth,
		frame.edgeSeconds,
		_edgeSeed);
}

float64 PeerQrPill::targetFill(crl::time now) const {
	if (_mode == Mode::Permanent) {
		return 1.;
	} else if (_mode != Mode::Temporary || _deadline <= _arrival) {
		return 0.;
	}
	return std::clamp(
		float64(_deadline - now) / (_deadline - _arrival),
		0.,
		1.);
}

QString PeerQrPill::stateText() const {
	switch (_mode) {
	case Mode::Fee: return _feeText.toString();
	case Mode::Temporary: return CountdownText(std::max(_seconds, 0));
	case Mode::Permanent: return tr::lng_no_paid_token_pill_permanent(tr::now);
	case Mode::Hidden: break;
	}
	return QString();
}

PeerQrPill::Transition PeerQrPill::freeTransition() const {
	switch (_mode) {
	case Mode::Fee: return Transition::Sweep;
	case Mode::Temporary: return Transition::Refill;
	case Mode::Permanent: return Transition::Retext;
	case Mode::Hidden: break;
	}
	return Transition::None;
}

void PeerQrPill::startTransition(Transition transition, crl::time now) {
	const auto frame = computeFrame(now);
	_fillFrom = (_transition == Transition::Shatter) ? 0. : frame.fill;
	_widthFrom = frame.pill.width();
	_transitionStartedAt = now;
	_transition = disabled() ? Transition::None : transition;
	_fillCarry = 0.;
	_particles.erase(
		ranges::remove_if(_particles, &Particle::confined),
		end(_particles));
	if (_transition == Transition::Sweep) {
		const auto &pill = frame.pill;
		for (auto i = 0; i != kFillBurst; ++i) {
			const auto shift = _random.value() * kFillBurstShare;
			spawnFill(frame, pill.x() + shift * pill.width(), now);
		}
	} else if (_transition == Transition::Shatter) {
		spawnShatter(frame, now);
	}
}

void PeerQrPill::stateChanged() {
	const auto shown = (_mode != Mode::Hidden);
	setVisible(shown);
	_button->setVisible(shown);
	if (shown) {
		_button->setAccessibleName(stateText());
		refreshButton(computeFrame(crl::now()));
	}
	checkAnimation();
	update();
}

void PeerQrPill::checkAnimation() {
	if (disabled()) {
		_animation.stop();
		_particles.clear();
		_transition = Transition::None;
		tick();
		return;
	}
	_timer.cancel();
	const auto now = crl::now();
	if (animationNeeded(now) && !_animation.animating()) {
		_lastStep = now;
		_animation.start();
	}
}

bool PeerQrPill::animationNeeded(crl::time now) const {
	return (_transition != Transition::None)
		|| !_particles.empty()
		|| (_mode == Mode::Temporary && now < _deadline);
}

bool PeerQrPill::animationCallback(crl::time now) {
	if (disabled() || _mode == Mode::Hidden) {
		return false;
	}
	const auto step = std::clamp(now - _lastStep, crl::time(0), kMaxStep);
	const auto seconds = step / 1000.;
	_lastStep = now;
	if (_transition != Transition::None
		&& now - _transitionStartedAt >= kFillDuration) {
		_transition = Transition::None;
	}
	const auto frame = computeFrame(now);
	emitParticles(frame, seconds, now);
	stepParticles(frame, seconds, now);
	refreshCountdown(now);
	refreshButton(frame);
	updateDirty(frame);
	return animationNeeded(now);
}

void PeerQrPill::tick() {
	if (_mode != Mode::Temporary || !disabled()) {
		_timer.cancel();
		return;
	}
	const auto now = crl::now();
	refreshCountdown(now);
	updatePill();
	const auto left = _deadline - now;
	if (left > 0) {
		_timer.callOnce((left - 1) % 1000 + 1);
	}
}

void PeerQrPill::refreshCountdown(crl::time now) {
	if (_mode != Mode::Temporary) {
		return;
	}
	const auto seconds = CountdownSeconds(_deadline - now);
	if (_seconds != seconds) {
		_seconds = seconds;
		_freeText.setText(CountdownText(seconds), !disabled());
	}
}

void PeerQrPill::refreshButton(const Frame &frame) {
	if (_mode != Mode::Hidden) {
		_button->setGeometry(frame.pill.toAlignedRect().translated(pos()));
	}
}

void PeerQrPill::updatePill() {
	if (_mode != Mode::Hidden) {
		const auto frame = computeFrame(crl::now());
		update(ScaledRect(
			frame.pill,
			frame.scale).toAlignedRect().marginsAdded({ 1, 1, 1, 1 }));
	}
}

void PeerQrPill::updateDirty(const Frame &frame) {
	auto dirty = ScaledRect(frame.pill, frame.scale);
	for (const auto &particle : _particles) {
		const auto radius = particle.radius
			* ((particle.halo > 0.) ? kHaloScale : 1.);
		dirty = dirty.united(QRectF(
			particle.position - QPointF(radius, radius),
			QSizeF(2. * radius, 2. * radius)));
	}
	const auto rect = dirty.toAlignedRect().marginsAdded({ 1, 1, 1, 1 });
	update(_dirty.united(rect));
	_dirty = rect;
}

void PeerQrPill::emitParticles(
		const Frame &frame,
		float64 seconds,
		crl::time now) {
	if (_transition == Transition::Sweep
		|| _transition == Transition::Refill) {
		_fillCarry += kFillRate * seconds;
		for (; _fillCarry >= 1.; _fillCarry -= 1.) {
			spawnFill(frame, frame.edge, now);
		}
	} else if (_mode == Mode::Temporary && frame.fill > 0.) {
		_emberCarry += kEmberRate * seconds;
		for (; _emberCarry >= 1.; _emberCarry -= 1.) {
			spawnEmber(frame, now);
		}
	}
}

void PeerQrPill::spawnFill(const Frame &frame, float64 x, crl::time now) {
	if (int(_particles.size()) >= kMaxParticles) {
		return;
	}
	const auto &pill = frame.pill;
	const auto kind = _random.value();
	const auto spark = (kind >= kFillDustShare)
		&& (kind < kFillDustShare + kFillSparkShare);
	const auto size = (kind < kFillDustShare)
		? kDustSize
		: spark
		? kSparkSize
		: kChunkSize;
	_particles.push_back({
		.position = QPointF(x, pill.y() + _random.value() * pill.height()),
		.velocity = QPointF(
			Dp(RandomIn(_random, kFillVelocityX)),
			-Dp(RandomIn(_random, kFillVelocityY))),
		.lift = Dp(kFillLift),
		.drag = kFillDrag,
		.radius = Dp(RandomIn(_random, size)) / 2.,
		.ceiling = pill.y() - Dp(kFillCeiling),
		.halo = spark ? kHaloAlpha : 0.,
		.born = now,
		.life = RandomIn(_random, kFillLife),
	});
}

void PeerQrPill::spawnEmber(const Frame &frame, crl::time now) {
	if (int(_particles.size()) >= kMaxParticles) {
		return;
	}
	const auto &pill = frame.pill;
	const auto radius = pill.height() / 2.;
	const auto inset = Dp(kEmberInset);
	const auto y = _random.value(
		pill.y() + inset,
		pill.y() + pill.height() - inset);
	const auto row = y - pill.y() - radius;
	const auto cap = pill.x()
		+ pill.width()
		- radius
		+ std::sqrt(std::max(radius * radius - row * row, 0.));
	const auto edge = edgeAt(frame, y);
	const auto feed = (_random.value() >= kEmberEdgeShare);
	const auto from = feed ? std::max(edge, cap - Dp(kEmberFeed)) : edge;
	const auto till = feed ? cap : std::min(edge + Dp(kEmberEdgeBand), cap);
	const auto position = QPointF(_random.value(from, till), y);
	if (from >= till || !InsidePill(pill, position)) {
		return;
	}
	const auto halo = (_random.value() < kEmberHaloShare);
	_particles.push_back({
		.position = position,
		.velocity = QPointF(
			Dp(RandomIn(_random, kEmberDriftX)),
			Dp(RandomIn(_random, kEmberDriftY))),
		.release = QPointF(
			Dp(RandomIn(_random, kEmberSpeedX)),
			-Dp(RandomIn(_random, kEmberSpeedY))),
		.radius = Dp(RandomIn(_random, kEmberSize)) / 2.,
		.ceiling = pill.y() - Dp(kCeiling),
		.reach = Dp(kEmberReach),
		.response = kEmberResponse,
		.halo = halo ? kHaloAlpha : 0.,
		.born = now,
		.life = RandomIn(_random, kEmberLife),
		.confined = true,
	});
}

void PeerQrPill::spawnShatter(const Frame &frame, crl::time now) {
	const auto &pill = frame.pill;
	const auto grid = Dp(kShatterGrid);
	const auto bottom = pill.y() + pill.height();
	auto points = std::vector<QPointF>();
	for (auto y = pill.y() + grid / 2.; y < bottom; y += grid) {
		for (auto x = pill.x() + grid / 2.; x < frame.edge; x += grid) {
			if (InsidePill(pill, QPointF(x, y))) {
				points.emplace_back(x, y);
			}
		}
	}
	const auto count = std::clamp(
		std::min(kShatterCount, kMaxParticles - int(_particles.size())),
		0,
		int(points.size()));
	for (auto i = 0; i != count; ++i) {
		const auto j = i + _random.index(int(points.size()) - i);
		std::swap(points[i], points[j]);
	}
	points.resize(count);
	const auto center = pill.center();
	for (const auto &point : points) {
		const auto delta = point - center;
		const auto length = std::hypot(delta.x(), delta.y());
		const auto direction = (length > 0.)
			? (delta / length)
			: QPointF(0., -1.);
		const auto spark = (_random.value() < kShatterSparkShare);
		const auto size = spark ? kSparkSize : kDustSize;
		_particles.push_back({
			.position = point,
			.velocity = direction * Dp(RandomIn(_random, kShatterSpeed))
				- QPointF(0., Dp(RandomIn(_random, kShatterRise))),
			.drag = kShatterDrag,
			.gravity = Dp(kShatterGravity),
			.radius = Dp(RandomIn(_random, size)) / 2.,
			.ceiling = pill.y() - Dp(kCeiling),
			.halo = spark ? kHaloAlpha : 0.,
			.born = now,
			.life = RandomIn(_random, kShatterLife),
			.gravityAfter = kShatterGravityDelay,
		});
	}
}

void PeerQrPill::stepParticles(
		const Frame &frame,
		float64 seconds,
		crl::time now) {
	for (auto &particle : _particles) {
		// WHY: embers smoulder inside the burnt glass and take the stream's
		// velocity only once out, so the stream leaves the pill's right end.
		if (particle.confined && !InsidePill(frame.pill, particle.position)) {
			particle.confined = false;
			particle.origin = particle.position;
			particle.fade = particle.reach;
		}
		if (!particle.confined && particle.response > 0.) {
			particle.velocity += (particle.release - particle.velocity)
				* std::min(1., particle.response * seconds);
		}
		particle.velocity *= std::max(0., 1. - particle.drag * seconds);
		auto acceleration = -particle.lift;
		if (now - particle.born >= particle.gravityAfter) {
			acceleration += particle.gravity;
		}
		particle.velocity.ry() += acceleration * seconds;
		particle.position += particle.velocity * seconds;
	}
	const auto dead = [&](const Particle &particle) {
		const auto &position = particle.position;
		return (now - particle.born >= particle.life)
			|| (CeilingFactor(position.y(), particle.ceiling) <= 0.)
			|| (Falloff(position, particle.origin, particle.fade) <= 0.);
	};
	_particles.erase(ranges::remove_if(_particles, dead), end(_particles));
}

void PeerQrPill::paintPill(QPainter &p, const Frame &frame) const {
	const auto &pill = frame.pill;
	const auto radius = pill.height() / 2.;
	p.setPen(Qt::NoPen);
	p.setBrush(_colors.control);
	p.drawRoundedRect(pill, radius, radius);

	const auto top = pill.y() - 1.;
	const auto bottom = pill.y() + pill.height() + 1.;
	auto white = QPainterPath(QPointF(0., top));
	auto glass = QPainterPath(QPointF(width(), top));
	for (auto i = 0; i <= kEdgeSamples; ++i) {
		const auto y = top + (bottom - top) * i / kEdgeSamples;
		const auto point = QPointF(edgeAt(frame, y), y);
		white.lineTo(point);
		glass.lineTo(point);
	}
	white.lineTo(0., bottom);
	glass.lineTo(width(), bottom);
	white.closeSubpath();
	glass.closeSubpath();
	if (frame.fill > 0. && frame.fillAlpha > 0.) {
		auto color = QColor(255, 255, 255);
		color.setAlphaF(kFillOpacity * frame.fillAlpha);
		p.save();
		p.setClipPath(white, Qt::IntersectClip);
		p.setBrush(color);
		p.drawRoundedRect(pill, radius, radius);
		p.restore();
	}

	const auto &font = st::PillFont();
	const auto star = QPointF(
		pill.x() + st::peerQrPillPadding.left(),
		pill.y() + (pill.height() - st::peerQrPillStarBox) / 2.);
	const auto text = QPointF(
		star.x() + st::peerQrPillStarBox + st::peerQrPillStarSkip,
		pill.y() + (pill.height() - font->height) / 2.);
	if (frame.feeAlpha > 0.) {
		p.save();
		p.setClipRect(pill, Qt::IntersectClip);
		if (frame.feeClipped) {
			p.setClipPath(glass, Qt::IntersectClip);
		}
		p.setOpacity(frame.feeAlpha);
		p.setPen(_colors.foreground);
		_feeText.draw(p, {
			.position = QPoint(
				int(pill.x()) + st::peerQrPillPadding.left(),
				int(base::SafeRound(text.y()))),
			.availableWidth = _feeText.maxWidth(),
		});
		p.restore();
	}
	const auto paintFree = [&](
			const QPainterPath &clip,
			const QImage &image,
			const QColor &color,
			float64 alpha) {
		if (alpha <= 0.) {
			return;
		}
		p.save();
		p.setClipRect(pill, Qt::IntersectClip);
		p.setClipPath(clip, Qt::IntersectClip);
		p.setOpacity(alpha);
		p.drawImage(star, image);
		_freeText.draw(
			p,
			int(base::SafeRound(text.x())),
			int(base::SafeRound(text.y())),
			color);
		p.restore();
	};
	paintFree(white, _crossedInk, _colors.ink, frame.freeAlpha);
	paintFree(glass, _crossedForeground, _colors.foreground, frame.glassAlpha);
}

void PeerQrPill::paintParticles(QPainter &p, crl::time now) const {
	p.setPen(Qt::NoPen);
	auto color = QColor(255, 255, 255);
	for (const auto &particle : _particles) {
		const auto age = float64(now - particle.born);
		const auto falloff = Falloff(
			particle.position,
			particle.origin,
			particle.fade);
		const auto alpha = std::clamp(1. - age / particle.life, 0., 1.)
			* CeilingFactor(particle.position.y(), particle.ceiling)
			* falloff;
		if (alpha <= 0.) {
			continue;
		}
		const auto radius = particle.radius * falloff;
		const auto &center = particle.position;
		if (particle.halo > 0.) {
			color.setAlphaF(alpha * particle.halo);
			p.setBrush(color);
			p.drawEllipse(center, radius * kHaloScale, radius * kHaloScale);
		}
		color.setAlphaF(alpha);
		p.setBrush(color);
		p.drawEllipse(center, radius, radius);
	}
}


} // namespace Ui
} // namespace peer_qr_pill_full_source

struct NativePeerQrFeePill::State {
    std::unique_ptr<peer_qr_pill_full_source::Ui::PeerQrPill> pill;
    NativeFreeQrState value;
    bool initialized=false,animated=true;
};
NativePeerQrFeePill::NativePeerQrFeePill(QWidget* parent):QWidget(parent),state_(std::make_unique<State>()){
    // Source RpWidget paints only its glass/particles on the parent backdrop.
    setAutoFillBackground(false);setAttribute(Qt::WA_NoSystemBackground);setStyleSheet("background:transparent;border:0;");
    peer_qr_pill_full_source::style::ratio=native_peer_qr_device_ratio(devicePixelRatioF());
    state_->pill=std::make_unique<peer_qr_pill_full_source::Ui::PeerQrPill>(parent,native_peer_qr_colors({}),this);
}
NativePeerQrFeePill::~NativePeerQrFeePill()=default;
QPushButton* NativePeerQrFeePill::button()const{return state_->pill->button();}
QPainterPath NativePeerQrFeePill::pillPath()const{return state_->pill->pillPath();}
void NativePeerQrFeePill::setPillPosition(int centerX,int top){state_->pill->setPillPosition(centerX,top);}
void NativePeerQrFeePill::setAnimationsEnabled(bool enabled){if(state_->animated==enabled)return;state_->animated=enabled;state_->pill->setDisabled(!enabled);}
void NativePeerQrFeePill::setColors(NativePeerQrColors colors){state_->pill->setColors(std::move(colors));}

void NativePeerQrFeePill::setQrState(NativeFreeQrState value,qint64 remaining,NativePeerQrColors colors){
    peer_qr_pill_full_source::style::ratio=native_peer_qr_device_ratio(devicePixelRatioF());state_->pill->setColors(std::move(colors));
    const auto now=peer_qr_pill_full_source::crl::now();const bool different=!state_->initialized||(value.price>0&&state_->value.price<=0)||value.mode!=state_->value.mode||(value.mode!=NativeFreeQrMode::Fee&&(value.link!=state_->value.link||value.arrival!=state_->value.arrival));
    if(value.price<=0)state_->pill->hidePill();
    else if(value.mode==NativeFreeQrMode::Fee){if(different||value.price!=state_->value.price)state_->pill->showFee(value.price);}
    else if(value.mode==NativeFreeQrMode::Permanent){if(different)state_->pill->showPermanent();}
    else{const auto deadline=now+remaining;if(different){const auto lifetime=value.deadline-value.arrival;state_->pill->showTemporary(deadline-lifetime,deadline);}else state_->pill->setDeadline(deadline);}
    state_->value=std::move(value);state_->initialized=true;button()->setText(state_->pill->label());button()->setAccessibleName(button()->text());button()->setEnabled(!state_->value.requesting);
}
void NativePeerQrFeePill::paintEvent(QPaintEvent* event){state_->pill->paintOwned(event);}

namespace {
NativeQrSwatch native_qr_with_emoji(NativeQrSwatch backdrop,const QStringList& picks){
    backdrop.key.emoji=picks;backdrop.appearance.emoji=picks;return backdrop;
}
NativeQrSwatch native_qr_backdrop_half(const std::optional<NativeQrSwatch>& swatch){
    if(!swatch||swatch->key.kind==NativeQrThemeKind::Gift)return {};
    auto result=*swatch;result.key.emoji.clear();result.appearance.emoji.clear();return result;
}
}
bool NativeQrAppearanceController::current(){
    if(invalidated_)return false;
    if(contextValid&&!contextValid()){invalidated_=true;queue_.clear();active_.reset();value_.saving.reset();++serial_;return false;}return true;
}
void NativeQrAppearanceController::publish(){const auto callback=changed;const auto snapshot=value_;if(callback)callback(snapshot);}
void NativeQrAppearanceController::applyServed(const NativeQrSwatch& swatch){value_.emojiPicks=swatch.key.emoji;value_.current=swatch;}
void NativeQrAppearanceController::setCatalog(std::vector<NativeQrSwatch> swatches){
    if(!current())return;value_.swatches=std::move(swatches);publish();
}
void NativeQrAppearanceController::setServed(NativeQrSwatch swatch,bool kept){
    if(!current())return;value_.served=swatch;
    if(!value_.chosen){if(kept||value_.shown)applyServed(swatch);else value_.pending=std::move(swatch);}publish();
}
void NativeQrAppearanceController::setCanSave(bool can){
    if(!current()||value_.canSave==can)return;value_.canSave=can;
    if(!can){queue_.clear();value_.saving=active_?std::make_optional(active_->swatch.key):std::nullopt;value_.chosen.reset();if(value_.served)applyServed(*value_.served);else{value_.emojiPicks.clear();value_.current.reset();}}
    publish();
}
void NativeQrAppearanceController::markShown(){
    if(!current())return;value_.shown=true;if(value_.pending){const auto pending=*value_.pending;value_.pending.reset();applyServed(pending);}publish();
}
void NativeQrAppearanceController::chooseBackdrop(const NativeQrThemeKey& key){
    if(!current()||!value_.canSave)return;
    const auto found=std::find_if(value_.swatches.begin(),value_.swatches.end(),[&](const auto& swatch){return swatch.key==key;});
    if(found==value_.swatches.end()||key.kind==NativeQrThemeKind::Gift)return;
    value_.chosen=native_qr_with_emoji(*found,value_.emojiPicks);value_.pending.reset();value_.current=value_.chosen;publish();
}
void NativeQrAppearanceController::toggleEmoji(QString key){
    if(!current()||!value_.canSave||key.isEmpty())return;
    auto& picks=value_.emojiPicks;const auto at=picks.indexOf(key);
    if(at>=0)picks.removeAt(at);else{if(picks.size()>=6)picks.removeFirst();picks.push_back(std::move(key));}
    value_.chosen=native_qr_with_emoji(native_qr_backdrop_half(value_.current),picks);value_.pending.reset();value_.current=value_.chosen;publish();
}
void NativeQrAppearanceController::chooseGift(NativeQrSwatch swatch){
    if(!current()||!value_.canSave||swatch.key.kind!=NativeQrThemeKind::Gift||!swatch.key.gift)return;
    value_.emojiPicks.clear();value_.chosen=std::move(swatch);value_.pending.reset();value_.current=value_.chosen;publish();
}
void NativeQrAppearanceController::revert(){
    if(!current())return;value_.chosen.reset();if(value_.served)applyServed(*value_.served);else{value_.emojiPicks.clear();value_.current.reset();}publish();
}
void NativeQrAppearanceController::save(){
    if(!current()||!value_.chosen||!value_.canSave)return;
    const auto baseline=value_.saving?value_.saving:value_.served?std::make_optional(value_.served->key):std::nullopt;
    if(baseline&&*baseline==value_.chosen->key)return;
    value_.saving=value_.chosen->key;queue_.push_back({++serial_,*value_.chosen});
    QPointer<NativeQrAppearanceController> guard(this);publish();if(guard)dispatchNext();
}
void NativeQrAppearanceController::dispatchNext(){
    if(!current()||active_||queue_.empty()||!value_.canSave)return;
    active_=std::move(queue_.front());queue_.pop_front();const auto request=*active_;const auto callback=requestSave;
    if(callback)callback(request.ticket,request.swatch.key);else completeSave(request.ticket,false,"This appearance is unavailable.");
}
void NativeQrAppearanceController::completeSave(quint64 ticket,bool success,QString error){
    if(!current()||!active_||active_->ticket!=ticket)return;
    const auto request=*active_;active_.reset();value_.saving=queue_.empty()?std::nullopt:std::make_optional(queue_.back().swatch.key);
    if(success){value_.served=request.swatch;if(!value_.chosen)applyServed(request.swatch);}
    QPointer<NativeQrAppearanceController> guard(this);publish();if(!guard)return;
    const auto callback=notice;if(callback&&!success&&!error.isEmpty())callback(std::move(error));if(guard)dispatchNext();
}


namespace qr_panel_source {
// Primary peer_qr_panel.cpp/peer_qr_colors_panel.cpp constants and math.
constexpr auto kOpenDuration=420,kCloseDuration=360,kContentInDelay=60,kContentInDuration=220,kContentOutDuration=220;
constexpr auto kColumns=6,kRows=3;
constexpr double kPeek=.4,kGlassAlpha=.25;
double circleSize(int width){return std::max((width-22-5*12)/6.,0.);}
double easedPart(qint64 elapsed,qint64 delay,qint64 duration){return native_peer_qr_source::anim::easeOutCubic(1.,std::clamp((elapsed-delay)/double(duration),0.,1.));}
struct RowState {double opacity=1.,scale=1.,rise=0.;};
RowState rowIn(int fromBottom,qint64 elapsed){const auto shown=easedPart(elapsed,fromBottom*60,220);return {shown,.85+.15*shown,8*(1.-shown)};}
RowState rowOut(int fromTop,qint64 elapsed){const auto hidden=easedPart(elapsed,fromTop*20,90);return {(1.-hidden)*(1.-std::clamp(elapsed/220.,0.,1.)),1.-.15*hidden,0.};}

QImage circleImage(const NativePeerQrAppearance& look,int size,int ratio){
    if(size<=0||!look.center.isValid())return {};
    QImage result(QSize(size,size)*ratio,QImage::Format_ARGB32_Premultiplied);result.setDevicePixelRatio(ratio);
    {QPainter p(&result);QLinearGradient gradient(QPointF(),QPointF(size,size));gradient.setStops({{0.,look.center},{1.,look.edge}});p.fillRect(QRect(0,0,size,size),gradient);}
    QImage mask(result.size(),QImage::Format_ARGB32_Premultiplied);mask.fill(Qt::transparent);
    {QPainter p(&mask);native_peer_qr_source::PainterHighQualityEnabler hq(p);p.setBrush(Qt::white);p.setPen(Qt::NoPen);p.drawEllipse(QRect(QPoint(),mask.size()));}
    {QPainter p(&result);p.setCompositionMode(QPainter::CompositionMode_DestinationIn);p.drawImage(QRectF(QPointF(),QSizeF(result.size())/ratio),mask);}
    return result;
}
bool needsHairline(const QImage& image,double radius){
    if(image.isNull())return false;const auto ratio=image.devicePixelRatio();const auto center=QPointF(image.width(),image.height())/2.;
    for(int i=0;i<8;++i){const auto angle=2.*M_PI*i/8.;const auto point=center+QPointF(std::cos(angle),std::sin(angle))*radius*ratio;const auto x=std::clamp(int(point.x()),0,image.width()-1),y=std::clamp(int(point.y()),0,image.height()-1);if(native_peer_qr_source::Ui::CountContrast(Qt::white,image.pixelColor(x,y))<1.5)return true;}return false;
}

QRegion innerRoundedRegion(QSize size,int radius){
    const auto width=size.width(),height=size.height();radius=std::max(std::min({radius,width/2,height/2}),0);
    auto result=QRegion(0,radius,width,height-2*radius);
    for(auto row=0;row!=radius;++row){const auto dy=radius-row;const auto inset=int(std::ceil(radius-std::sqrt(double(radius*radius-dy*dy))));result+=QRect(inset,row,width-2*inset,1);result+=QRect(inset,height-row-1,width-2*inset,1);}return result;
}
}
struct NativePeerQrPanel::State {
    QPointer<QWidget> content;QRect island;QColor islandColor,openColor=QColor::fromRgbF(1.,1.,1.,.25);
    bool shown=false,masked=true;double progress=0.,from=0.;QElapsedTimer clock;QTimer timer;QImage cache;std::optional<qint64> openedAtClose;
    State(){clock.start();timer.setInterval(16);timer.setTimerType(Qt::PreciseTimer);}
};
NativePeerQrPanel::NativePeerQrPanel(QWidget* parent):QWidget(parent),state_(std::make_unique<State>()){
    setObjectName("peerQrAppearancePanel");setAutoFillBackground(false);setAttribute(Qt::WA_NoSystemBackground);setStyleSheet("background:transparent;border:0;padding:0;");
    QObject::connect(&state_->timer,&QTimer::timeout,this,[this]{advance();});hide();
}
NativePeerQrPanel::~NativePeerQrPanel()=default;
void NativePeerQrPanel::setContent(QWidget* content,bool masked){
    if(state_->content&&state_->content!=content)state_->content->hide();state_->content=content;state_->masked=masked;state_->cache={};if(content){content->setParent(this);updateContent();content->setVisible(state_->shown&&(!masked||!state_->timer.isActive()));}update();
}
void NativePeerQrPanel::setIslandRect(QRect island){state_->island=island;update();}
void NativePeerQrPanel::setColors(QColor island,QColor open){state_->islandColor=island;state_->openColor=open;update();}
void NativePeerQrPanel::setToggled(bool shown,bool animated){
    if(state_->shown==shown)return;
    state_->openedAtClose=(!shown&&state_->timer.isActive())?std::make_optional(state_->clock.elapsed()):std::nullopt;
    state_->shown=shown;state_->from=state_->progress;state_->clock.restart();if(shown)show();
    if(state_->content&&state_->masked){state_->cache=state_->content->grab().toImage();state_->content->hide();}
    if(animated)state_->timer.start();else{state_->timer.stop();state_->progress=shown?1.:0.;state_->cache={};if(state_->content)state_->content->setVisible(shown);if(!shown)hide();}
    update();if(changed)changed();
}
bool NativePeerQrPanel::toggled()const{return state_->shown;}
double NativePeerQrPanel::progress()const{return state_->progress;}
NativeQrPanelPhase NativePeerQrPanel::phase()const{return {state_->clock.elapsed(),state_->shown,state_->timer.isActive(),state_->openedAtClose};}
QPainterPath NativePeerQrPanel::glassPath()const{
    const auto progress=state_->progress;const QRectF from(state_->island.translated(-pos())),till(rect());const auto lerp=[&](double a,double b){return a+(b-a)*progress;};
    const QRectF glass(lerp(from.x(),till.x()),lerp(from.y(),till.y()),lerp(from.width(),till.width()),lerp(from.height(),till.height()));
    const auto radius=std::min(state_->island.height()/2.+(24.-state_->island.height()/2.)*progress,std::min(glass.width(),glass.height())/2.);QPainterPath path;path.addRoundedRect(glass,radius,radius);return path;
}
bool NativePeerQrPanel::insideGlass(QPoint point)const{return glassPath().contains(QPointF(point));}
void NativePeerQrPanel::advance(){
    const auto duration=state_->shown?420:360;const auto part=std::clamp(state_->clock.elapsed()/double(duration),0.,1.);
    QEasingCurve curve(QEasingCurve::BezierSpline);curve.addCubicBezierSegment({.16,1.},{.3,1.},{1.,1.});
    state_->progress=state_->from+((state_->shown?1.:0.)-state_->from)*curve.valueForProgress(part);
    if(part>=1.){state_->timer.stop();state_->progress=state_->shown?1.:0.;state_->openedAtClose.reset();state_->cache={};if(state_->content)state_->content->setVisible(state_->shown);if(!state_->shown)hide();}
    update();if(state_->content&&!state_->masked)state_->content->update();if(changed)changed();
}
void NativePeerQrPanel::updateContent(){if(!state_->content)return;state_->content->setGeometry(state_->masked?rect().adjusted(1,1,-1,-1):rect());if(state_->masked)state_->content->setMask(qr_panel_source::innerRoundedRegion(state_->content->size(),23));else state_->content->clearMask();}
void NativePeerQrPanel::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);updateContent();}
void NativePeerQrPanel::paintEvent(QPaintEvent*){
    QPainter painter(this);native_peer_qr_source::PainterHighQualityEnabler hq(painter);const auto path=glassPath();
    const auto color=state_->islandColor.isValid()?native_peer_qr_source::anim::color(state_->islandColor,state_->openColor,state_->progress):state_->openColor;painter.fillPath(path,color);
    if(!state_->cache.isNull()){
        const auto elapsed=state_->clock.elapsed();auto opacity=state_->shown?qr_panel_source::easedPart(elapsed,60,220):1.-std::clamp(elapsed/220.,0.,1.);
        if(!state_->shown&&state_->openedAtClose)opacity*=qr_panel_source::easedPart(*state_->openedAtClose,60,220);
        painter.setClipPath(path);painter.setOpacity(opacity);painter.drawImage(1,1,state_->cache);
    }
}
void NativePeerQrPanel::mousePressEvent(QMouseEvent* event){if(!insideGlass(event->position().toPoint())&&outsidePressed){outsidePressed();event->accept();}else QWidget::mousePressEvent(event);}

struct NativePeerQrColorsPanel::State {
    NativePeerQrPanel* panel=nullptr;std::vector<NativeQrSwatch> swatches;std::optional<NativeQrThemeKey> selected;
    int scroll=0,pressed=-1,was=-1;QVariantAnimation ring;
};
NativePeerQrColorsPanel::NativePeerQrColorsPanel(NativePeerQrPanel* parent):QWidget(parent),state_(std::make_unique<State>()){
    state_->panel=parent;setObjectName("peerQrColorsGrid");setAccessibleName("QR code colors");setFocusPolicy(Qt::StrongFocus);setMouseTracking(true);setAttribute(Qt::WA_NoSystemBackground);setAutoFillBackground(false);setStyleSheet("background:transparent;border:0;padding:0;");
    state_->ring.setStartValue(0.);state_->ring.setEndValue(1.);state_->ring.setDuration(220);state_->ring.setEasingCurve(QEasingCurve::OutCubic);connect(&state_->ring,&QVariantAnimation::valueChanged,this,[this]{update();});
}
NativePeerQrColorsPanel::~NativePeerQrColorsPanel()=default;
int NativePeerQrColorsPanel::height_for_width(int width){const auto size=qr_panel_source::circleSize(width);return 11+int(std::round(3*(size+12)+.4*size));}
double NativePeerQrColorsPanel::circleSize()const{return qr_panel_source::circleSize(width());}
int NativePeerQrColorsPanel::scrollMaximum()const{const auto rows=(int(state_->swatches.size())+5)/6;return std::max(0,int(std::ceil(22+rows*circleSize()+std::max(0,rows-1)*12))-height());}
int NativePeerQrColorsPanel::selectedIndex()const{if(!state_->selected)return -1;auto key=*state_->selected;key.emoji.clear();for(int i=0;i<int(state_->swatches.size());++i){auto candidate=state_->swatches[i].key;candidate.emoji.clear();if(key==candidate)return i;}return -1;}
void NativePeerQrColorsPanel::setSwatches(std::vector<NativeQrSwatch> swatches){if(state_->swatches==swatches)return;state_->swatches=std::move(swatches);state_->scroll=std::clamp(state_->scroll,0,scrollMaximum());state_->pressed=-1;state_->was=-1;state_->ring.stop();update();}
void NativePeerQrColorsPanel::setSelected(std::optional<NativeQrThemeKey> key,bool animated){if(state_->selected==key)return;state_->was=selectedIndex();state_->selected=std::move(key);if(animated&&isVisible())state_->ring.start();else state_->ring.stop();update();}
QRectF NativePeerQrColorsPanel::circleRect(int index)const{const auto size=circleSize();return {11+(index%6)*(size+12),11+(index/6)*(size+12)-state_->scroll,size,size};}
int NativePeerQrColorsPanel::circleAt(QPoint point)const{for(int i=0;i<int(state_->swatches.size());++i){const auto circle=circleRect(i);const auto delta=QPointF(point)-circle.center();if(QPointF::dotProduct(delta,delta)<=circle.width()*circle.width()/4.)return i;}return -1;}
void NativePeerQrColorsPanel::scrollToSelected(){const auto index=selectedIndex();if(index<0)return;const auto rect=circleRect(index);if(rect.top()<11)state_->scroll+=int(std::floor(rect.top()))-11;else if(rect.bottom()>height()-11)state_->scroll+=int(std::ceil(rect.bottom()))-height()+11;state_->scroll=std::clamp(state_->scroll,0,scrollMaximum());update();}
void NativePeerQrColorsPanel::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);state_->scroll=std::clamp(state_->scroll,0,scrollMaximum());}
void NativePeerQrColorsPanel::paintEvent(QPaintEvent*){
    const auto ratio=native_peer_qr_device_ratio(devicePixelRatioF());QImage canvas(size()*ratio,QImage::Format_ARGB32_Premultiplied);canvas.setDevicePixelRatio(ratio);canvas.fill(Qt::transparent);QPainter p(&canvas);native_peer_qr_source::PainterHighQualityEnabler hq(p);p.setClipPath(state_->panel->glassPath());
    const auto phase=state_->panel->phase();const auto side=circleSize();int first=-1,last=-1;
    for(int i=0;i<int(state_->swatches.size());i+=6){auto rect=circleRect(i);if(rect.bottom()>0&&rect.top()<height()){if(first<0)first=i/6;last=i/6;}}
    const auto selected=selectedIndex();const auto progress=state_->ring.state()==QAbstractAnimation::Running?state_->ring.currentValue().toDouble():1.;
    for(int row=first;row>=0&&row<=last;++row){qr_panel_source::RowState rs;
        if(phase.animating){rs=phase.shown?qr_panel_source::rowIn(last-row,phase.elapsed):qr_panel_source::rowOut(row-first,phase.elapsed);if(!phase.shown&&phase.openedAtClose){const auto in=qr_panel_source::rowIn(last-row,*phase.openedAtClose);rs.opacity*=in.opacity;rs.scale*=in.scale;rs.rise=in.rise;}}
        p.save();p.setOpacity(rs.opacity);const auto center=QPointF(width()/2.,circleRect(row*6).center().y());p.translate(center+QPointF(0,rs.rise));p.scale(rs.scale,rs.scale);p.translate(-center);
        for(int index=row*6;index<std::min(int(state_->swatches.size()),(row+1)*6);++index){const auto rect=circleRect(index);const auto& look=state_->swatches[index].appearance;const auto image=qr_panel_source::circleImage(look,int(std::round(side)),ratio);const auto imageSide=image.width()/image.devicePixelRatio();p.drawImage(rect.center()-QPointF(imageSide,imageSide)/2.,image);
            if(index==selected||(index==state_->was&&state_->ring.state()==QAbstractAnimation::Running)){
                const bool active=index==selected;const auto inset=active?6.:(6.+(1.-6.)*progress);const auto width=active?2.:2.*(1.-progress);const auto opacity=active?progress:1.;auto ring=rect.adjusted(inset,inset,-inset,-inset);if(active){const auto size=ring.size()*(.8+.2*progress);ring=QRectF(ring.center()-QPointF(size.width(),size.height())/2.,size);}const auto was=p.opacity();p.setOpacity(was*opacity);p.setBrush(Qt::NoBrush);
                const bool hairline=qr_panel_source::needsHairline(image,side/2.-6.);
                if(hairline){p.setPen(QPen(QColor(0,0,0,38),width*2));p.drawEllipse(ring);}p.setPen(QPen(Qt::white,width));p.drawEllipse(ring);p.setOpacity(was);
            }
        }p.restore();
    }
    p.setClipping(false);p.setCompositionMode(QPainter::CompositionMode_DestinationIn);p.setPen(Qt::NoPen);if(state_->scroll>0){QLinearGradient gradient(0,0,0,14);gradient.setStops({{0.,Qt::transparent},{1.,Qt::white}});p.fillRect(QRect(0,0,width(),14),gradient);}if(state_->scroll<scrollMaximum()){QLinearGradient gradient(0,height()-14,0,height());gradient.setStops({{0.,Qt::white},{1.,Qt::transparent}});p.fillRect(QRect(0,height()-14,width(),14),gradient);}p.end();QPainter(this).drawImage(0,0,canvas);
}
void NativePeerQrColorsPanel::mouseMoveEvent(QMouseEvent* event){setCursor(circleAt(event->position().toPoint())>=0?Qt::PointingHandCursor:Qt::ArrowCursor);}
void NativePeerQrColorsPanel::mousePressEvent(QMouseEvent* event){const auto point=event->position().toPoint();if(!state_->panel->insideGlass(point)){state_->pressed=-1;if(state_->panel->outsidePressed)state_->panel->outsidePressed();return;}if(event->button()==Qt::LeftButton&&state_->panel->toggled())state_->pressed=circleAt(point);}
void NativePeerQrColorsPanel::mouseReleaseEvent(QMouseEvent* event){const auto pressed=std::exchange(state_->pressed,-1);if(pressed>=0&&event->button()==Qt::LeftButton&&state_->panel->toggled()&&circleAt(event->position().toPoint())==pressed&&picked)picked(state_->swatches[pressed].key);}
void NativePeerQrColorsPanel::wheelEvent(QWheelEvent* event){const auto delta=!event->pixelDelta().isNull()?event->pixelDelta().y():event->angleDelta().y()/2;state_->scroll=std::clamp(state_->scroll-delta,0,scrollMaximum());update();event->accept();}
void NativePeerQrColorsPanel::keyPressEvent(QKeyEvent* event){int delta=0;if(event->key()==Qt::Key_Left)delta=-1;if(event->key()==Qt::Key_Right)delta=1;if(event->key()==Qt::Key_Up)delta=-6;if(event->key()==Qt::Key_Down)delta=6;if(delta&&!state_->swatches.empty()){const auto index=std::clamp(selectedIndex()+delta,0,int(state_->swatches.size())-1);if(picked)picked(state_->swatches[index].key);scrollToSelected();event->accept();return;}QWidget::keyPressEvent(event);}


namespace qr_gifts_source {
using float64=double;template<class T>using not_null=T;template<class T>using Fn=std::function<T>;
using PeerQrSwatch=NativeQrSwatch;using PeerQrAppearance=NativePeerQrAppearance;
using PainterHighQualityEnabler=native_peer_qr_source::PainterHighQualityEnabler;
using native_peer_qr_source::Ui::CountContrast;
namespace Ui=Field::Ui;
namespace Text=Field::Ui::Text;
namespace style {int DevicePixelRatio(){return Field::style::DevicePixelRatio();}}
namespace base {template<class K,class V>using flat_map=std::map<K,V>;}
namespace Emoji {int GetSizeNormal(){return 18*style::DevicePixelRatio();}int GetSizeLarge(){return 24*style::DevicePixelRatio();}}
namespace st {constexpr int peerQrPanelPadding=11,peerQrGiftSkip=9,peerQrGiftRadius=14,peerQrSwatchRing=2,peerQrSwatchRingInset=6;}
namespace anim {enum class type{normal,instant};bool Disabled(){return Field::anim::Disabled();}using native_peer_qr_source::anim::with_alpha;using native_peer_qr_source::anim::easeOutCubic;}
namespace Animations {using Simple=qr_animated_string_source::Ui::Animations::Simple;}
constexpr auto kHairlineContrast=1.5,kHairlineAlpha=.15,kHairlineWidthRatio=2.;constexpr auto kRingDuration=320-100;
struct PatternPoint {QPointF position;float64 scale=1.,opacity=1.;};
bool PeerQrRingNeedsHairline(QColor color);
void PaintBgPoints(QPainter&,const std::vector<PatternPoint>&,base::flat_map<float64,QImage>&,not_null<Ui::Text::CustomEmoji*>,const QColor&,const QRect&,float64 shown=1.);

class PeerQrSelectionRing final {
public:
	void select(
		int index,
		anim::type animated,
		bool visible,
		Fn<void()> repaint);
	void reset(int index);
	[[nodiscard]] int selectedIndex() const;
	void paint(
		QPainter &p,
		int index,
		QRectF rect,
		float64 minScale,
		bool hairline,
		std::optional<float64> radius = std::nullopt) const;

private:
	Animations::Simple _animation;
	int _selectedIndex = -1;
	int _wasIndex = -1;

};

bool PeerQrRingNeedsHairline(QColor color) {
	return CountContrast(QColor(255, 255, 255), color) < kHairlineContrast;
}

void PeerQrSelectionRing::select(
		int index,
		anim::type animated,
		bool visible,
		Fn<void()> repaint) {
	if (_selectedIndex == index) {
		return;
	}
	_wasIndex = std::exchange(_selectedIndex, index);
	if (animated == anim::type::normal && !anim::Disabled() && visible) {
		_animation.start(repaint, 0., 1., kRingDuration, anim::easeOutCubic);
	} else {
		_animation.stop();
	}
	repaint();
}

void PeerQrSelectionRing::reset(int index) {
	_selectedIndex = index;
	_wasIndex = -1;
	_animation.stop();
}

int PeerQrSelectionRing::selectedIndex() const {
	return _selectedIndex;
}

void PeerQrSelectionRing::paint(
		QPainter &p,
		int index,
		QRectF rect,
		float64 minScale,
		bool hairline,
		std::optional<float64> radius) const {
	const auto selected = (index == _selectedIndex);
	if (!selected && (index != _wasIndex || !_animation.animating())) {
		return;
	}
	const auto progress = _animation.value(1.);
	const auto line = float64(st::peerQrSwatchRing);
	const auto rest = float64(st::peerQrSwatchRingInset);
	const auto inset = selected ? rest : (rest + (line / 2. - rest) * progress);
	const auto width = selected ? line : (line * (1. - progress));
	const auto opacity = selected ? progress : 1.;
	if (width <= 0. || opacity <= 0.) {
		return;
	}
	auto ring = rect.marginsRemoved({ inset, inset, inset, inset });
	auto corner = radius ? (*radius - inset) : 0.;
	if (selected) {
		const auto scale = minScale + (1. - minScale) * progress;
		const auto size = ring.size() * scale;
		ring = QRectF(
			ring.center() - QPointF(size.width(), size.height()) / 2.,
			size);
		corner *= scale;
	}
	const auto stroke = [&] {
		if (radius) {
			p.drawRoundedRect(ring, corner, corner);
		} else {
			p.drawEllipse(ring);
		}
	};
	const auto was = p.opacity();
	p.setOpacity(was * opacity);
	p.setBrush(Qt::NoBrush);
	if (hairline) {
		p.setPen(QPen(
			anim::with_alpha(QColor(0, 0, 0), kHairlineAlpha),
			width * kHairlineWidthRatio));
		stroke();
	}
	p.setPen(QPen(QColor(255, 255, 255), width));
	stroke();
	p.setOpacity(was);
}

void PrepareImage(
		QImage &image,
		not_null<Ui::Text::CustomEmoji*> emoji,
		const PatternPoint &point,
		const QColor &patternColor) {
	if (!image.isNull() || !emoji->ready()) {
		return;
	}
	const auto ratio = style::DevicePixelRatio();
	const auto size = Emoji::GetSizeNormal() / ratio;
	image = QImage(
		2 * QSize(size, size) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(ratio);
	image.fill(Qt::transparent);
	auto p = QPainter(&image);
	auto hq = PainterHighQualityEnabler(p);
	p.setOpacity(point.opacity);
	if (point.scale < 1.) {
		p.translate(size, size);
		p.scale(point.scale, point.scale);
		p.translate(-size, -size);
	}
	const auto shift = (2 * size - (Emoji::GetSizeLarge() / ratio)) / 2;
	emoji->paint(p, {
		.textColor = patternColor,
		.position = QPoint(shift, shift),
		.paused = true,
	});
}

const std::vector<PatternPoint> &PatternBgPointsSmall() {
	static const auto kSmall = 0.45;
	static const auto kFaded = 0.2;
	static const auto kLarge = 0.55;
	static const auto kOpaque = 0.3;
	static const auto result = std::vector<PatternPoint>{
		{ { 0.5, 0.066 }, kSmall, kFaded },

		{ { 0.177, 0.168 }, kSmall, kFaded },
		{ { 0.822, 0.168 }, kSmall, kFaded },

		{ { 0.37, 0.168 }, kLarge, kOpaque },
		{ { 0.63, 0.168 }, kLarge, kOpaque },

		{ { 0.277, 0.308 }, kSmall, kOpaque },
		{ { 0.723, 0.308 }, kSmall, kOpaque },

		{ { 0.13, 0.42 }, kSmall, kFaded },
		{ { 0.87, 0.42 }, kSmall, kFaded },

		{ { 0.27, 0.533 }, kLarge, kOpaque },
		{ { 0.73, 0.533 }, kLarge, kOpaque },

		{ { 0.2, 0.73 }, kSmall, kFaded },
		{ { 0.8, 0.73 }, kSmall, kFaded },

		{ { 0.302, 0.825 }, kLarge, kOpaque },
		{ { 0.698, 0.825 }, kLarge, kOpaque },

		{ { 0.5, 0.876 }, kLarge, kFaded },

		{ { 0.144, 0.936 }, kSmall, kFaded },
		{ { 0.856, 0.936 }, kSmall, kFaded },
	};
	return result;
}

void PaintBgPoints(
		QPainter &p,
		const std::vector<PatternPoint> &points,
		base::flat_map<float64, QImage> &cache,
		not_null<Ui::Text::CustomEmoji*> emoji,
		const QColor &patternColor,
		const QRect &rect,
		float64 shown) {
	const auto origin = rect.topLeft();
	const auto width = rect.width();
	const auto height = rect.height();
	const auto ratio = style::DevicePixelRatio();
	const auto paintPoint = [&](const PatternPoint &point) {
		const auto key = (1. + point.opacity) * 10. + point.scale;
		auto &image = cache[key];
		PrepareImage(image, emoji, point, patternColor);
		if (!image.isNull()) {
			const auto position = origin + QPoint(
				int(point.position.x() * width),
				int(point.position.y() * height));
			if (shown < 1.) {
				p.save();
				p.translate(position);
				p.scale(shown, shown);
				p.translate(-position);
			}
			const auto size = image.size() / ratio;
			p.drawImage(
				position - QPoint(size.width() / 2, size.height() / 2),
				image);
			if (shown < 1.) {
				p.restore();
			}
		}
	};
	for (const auto &point : points) {
		paintPoint(point);
	}
}

constexpr auto kColumns = 3;
constexpr auto kWideTileRatio = 1.28;
constexpr auto kTileModelRatio = 0.82;
constexpr auto kPatternBlockRatio = 5. / 3.;
constexpr auto kPatternBlockShift = 1. / 3.;
constexpr auto kRingMinScale = 0.9;
constexpr auto kEmptyTextOpacity = 0.7;

enum class Layout {
	Loading,
	Empty,
	One,
	Two,
	Three,
	Grid,
};

struct Tile {
	PeerQrSwatch swatch;
	std::unique_ptr<Text::CustomEmoji> model;
	std::unique_ptr<Text::CustomEmoji> pattern;
	QImage background;
	base::flat_map<float64, QImage> patternCache;
	bool patterned = false;
	bool hairline = false;
};

[[nodiscard]] Layout ChooseLayout(int count, bool complete) {
	if (!count) {
		return Layout::Empty;
	} else if (!complete || count > kColumns) {
		return Layout::Grid;
	}
	return (count == 1)
		? Layout::One
		: (count == 2)
		? Layout::Two
		: Layout::Three;
}

[[nodiscard]] bool IsWide(Layout layout) {
	return (layout == Layout::One) || (layout == Layout::Two);
}

[[nodiscard]] float64 SquareSize(int width) {
	const auto inner = width - 2 * st::peerQrPanelPadding;
	const auto skip = st::peerQrGiftSkip;
	return std::max((inner - (kColumns - 1) * skip) / float64(kColumns), 0.);
}

[[nodiscard]] QRect SnapRect(QRectF rect) {
	const auto left = int(std::round(rect.x()));
	const auto top = int(std::round(rect.y()));
	return QRect(
		left,
		top,
		int(std::round(rect.x() + rect.width())) - left,
		int(std::round(rect.y() + rect.height())) - top);
}

[[nodiscard]] QImage PrepareBackground(
		const PeerQrAppearance &appearance,
		QSize size) {
	const auto ratio = style::DevicePixelRatio();
	auto result = QImage(
		size * ratio,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		auto hq = PainterHighQualityEnabler(p);
		const auto rect = QRectF(QPointF(), QSizeF(size));
		auto gradient = QRadialGradient(
			rect.center(),
			std::max(rect.width(), rect.height()) / 2.);
		gradient.setStops({
			{ 0., appearance.center },
			{ 1., appearance.edge },
		});
		const auto radius = float64(st::peerQrGiftRadius);
		p.setPen(Qt::NoPen);
		p.setBrush(gradient);
		p.drawRoundedRect(rect, radius, radius);
	}
	return result;
}

void PaintPattern(
		QImage &background,
		not_null<Text::CustomEmoji*> pattern,
		base::flat_map<float64, QImage> &cache,
		const QColor &color) {
	const auto ratio = background.devicePixelRatio();
	const auto width = int(std::round(background.width() / ratio));
	const auto height = int(std::round(background.height() / ratio));
	const auto block = height * kPatternBlockRatio;
	const auto count = int(std::ceil(width / block));
	const auto radius = float64(st::peerQrGiftRadius);
	auto clip = QPainterPath();
	clip.addRoundedRect(QRectF(0., 0., width, height), radius, radius);
	auto p = QPainter(&background);
	auto hq = PainterHighQualityEnabler(p);
	p.setClipPath(clip);
	for (auto k = 0; k != count; ++k) {
		const auto left = k * block - height * kPatternBlockShift;
		PaintBgPoints(
			p,
			PatternBgPointsSmall(),
			cache,
			pattern,
			color,
			SnapRect(QRectF(left, 0., block, height)));
	}
}

} // namespace qr_gifts_source

struct NativePeerQrGiftsPanel::State {
    explicit State(NativePeerQrPanel* value):panel(value){clock.start();timer.setInterval(16);timer.setTimerType(Qt::PreciseTimer);}
    NativePeerQrPanel* panel;std::vector<qr_gifts_source::Tile> tiles;
    qr_gifts_source::Layout layout=qr_gifts_source::Layout::Loading;
    qr_gifts_source::PeerQrSelectionRing ring;
    std::optional<NativeQrThemeKey> selected;
    std::shared_ptr<NativeQrArtSource> art=std::make_shared<NativeQrArtSource>();
    QLabel* sticker=nullptr;QLabel* title=nullptr;QLabel* text=nullptr;QLabel* error=nullptr;QPushButton* browse=nullptr;
    NativePeerQrColors colors=native_peer_qr_colors({});
    bool complete=false,browseShown=true,own=true,animated=true,modelAnimated=true,loading=true,loadNotified=false;
    int scroll=0,pressed=-1,emptyHeight=0;QElapsedTimer clock;QTimer timer;
    double square(int width)const{return qr_gifts_source::SquareSize(width);}
    int contentHeight(int width)const{
        if(layout==qr_gifts_source::Layout::Loading)return 0;if(layout==qr_gifts_source::Layout::Empty)return emptyHeight;
        const auto side=square(width);const auto rows=(int(tiles.size())+2)/3;return int(std::ceil(22+(qr_gifts_source::IsWide(layout)?side*1.28:rows*side+(rows-1)*9)));
    }
    QRect tileRect(int index,int width)const{
        const auto side=square(width);if(qr_gifts_source::IsWide(layout)){const auto inner=width-22.;const auto tile=layout==qr_gifts_source::Layout::One?inner:(inner-9)/2.;return qr_gifts_source::SnapRect(QRectF(11+index*(tile+9),11-scroll,tile,side*1.28));}
        return qr_gifts_source::SnapRect(QRectF(11+(index%3)*(side+9),11+(index/3)*(side+9)-scroll,side,side));
    }
    int at(QPoint point,int width)const{for(int i=0;i<int(tiles.size());++i)if(tileRect(i,width).contains(point))return i;return -1;}
};
NativePeerQrGiftsPanel::NativePeerQrGiftsPanel(NativePeerQrPanel* parent):QWidget(parent),state_(std::make_unique<State>(parent)){
    setObjectName("peerQrGiftsGrid");setAccessibleName("QR code gifts");setAutoFillBackground(false);setAttribute(Qt::WA_NoSystemBackground);setMouseTracking(true);setStyleSheet("background:transparent;border:0;padding:0;");
    state_->sticker=new QLabel(this);state_->sticker->setObjectName("peerQrGiftEmptySticker");state_->sticker->setFixedSize(80,80);
    state_->title=new QLabel("No gifts yet",this);state_->title->setObjectName("peerQrGiftsEmptyTitle");state_->title->setAlignment(Qt::AlignCenter);QFont titleFont("Open Sans");titleFont.setPixelSize(15);titleFont.setWeight(QFont::DemiBold);state_->title->setFont(titleFont);
    state_->text=new QLabel(this);state_->text->setObjectName("peerQrGiftsEmptyText");state_->text->setWordWrap(true);state_->text->setAlignment(Qt::AlignHCenter|Qt::AlignTop);QFont font("Open Sans");font.setPixelSize(13);state_->text->setFont(font);
    state_->browse=new QPushButton("Browse Gifts",this);state_->browse->setObjectName("peerQrBrowseGifts");state_->browse->setFont(font);state_->browse->setFixedHeight(34);state_->browse->setCursor(Qt::PointingHandCursor);state_->browse->setAutoDefault(false);
    state_->error=new QLabel(this);state_->error->setObjectName("peerQrGiftsError");state_->error->setWordWrap(true);state_->error->setAlignment(Qt::AlignCenter);state_->error->setFont(font);
    connect(state_->browse,&QPushButton::clicked,this,[this]{const auto callback=browse;if(callback)callback();});
    connect(&state_->timer,&QTimer::timeout,this,[this]{if(isVisible()){if(state_->layout==qr_gifts_source::Layout::Empty)state_->sticker->setPixmap(desktop_assets::native_peer_qr_empty_frame(state_->animated?int(state_->clock.elapsed()*60/1000)%180:0,devicePixelRatioF()));update();}});setColors(state_->colors);setBrowseShown(true,true);relayout();
}
NativePeerQrGiftsPanel::~NativePeerQrGiftsPanel()=default;
void NativePeerQrGiftsPanel::setGifts(std::vector<NativeQrSwatch> gifts,bool complete){
    const auto previous=state_->layout;auto tiles=std::vector<qr_gifts_source::Tile>();tiles.reserve(gifts.size());
    for(auto& swatch:gifts){auto found=std::find_if(state_->tiles.begin(),state_->tiles.end(),[&](const auto& tile){return tile.swatch==swatch;});if(found!=state_->tiles.end())tiles.push_back(std::move(*found));else{qr_gifts_source::Tile tile;tile.hairline=qr_gifts_source::PeerQrRingNeedsHairline(swatch.appearance.edge);tile.swatch=std::move(swatch);tiles.push_back(std::move(tile));}}
    state_->tiles=std::move(tiles);state_->complete=complete;state_->loading=false;state_->layout=qr_gifts_source::ChooseLayout(int(state_->tiles.size()),complete);state_->loadNotified=false;state_->error->clear();
    if(state_->layout==qr_gifts_source::Layout::Empty&&previous!=state_->layout){state_->clock.restart();state_->sticker->setPixmap(desktop_assets::native_peer_qr_empty_frame(0,devicePixelRatioF()));}state_->pressed=-1;state_->ring.reset(-1);const auto selected=state_->selected;state_->selected.reset();setSelected(selected,false);relayout();update();QPointer<NativePeerQrGiftsPanel> guard(this);checkLoadMore();if(guard&&openHeightChanged){const auto callback=openHeightChanged;callback();}
}
void NativePeerQrGiftsPanel::setLoading(bool loading,QString error){state_->loading=loading;state_->error->setText(error);if(loading&&state_->tiles.empty())state_->layout=qr_gifts_source::Layout::Loading;relayout();update();if(openHeightChanged)openHeightChanged();}
void NativePeerQrGiftsPanel::setBrowseShown(bool shown,bool own){state_->browseShown=shown;state_->own=own;state_->text->setText(own?"Use any collectible gift you own to style your QR code.":"There are no collectible gifts here yet.");relayout();if(openHeightChanged)openHeightChanged();}
void NativePeerQrGiftsPanel::setColors(NativePeerQrColors colors){
    state_->colors=colors;auto weak=colors.foreground;weak.setAlphaF(weak.alphaF()*.7);state_->title->setStyleSheet(QString("background:transparent;color:%1;font-family:'Open Sans';font-size:15px;font-weight:600;").arg(colors.foreground.name()));state_->text->setStyleSheet(QString("background:transparent;color:%1;font-family:'Open Sans';font-size:13px;").arg(weak.name(QColor::HexArgb)));state_->error->setStyleSheet(state_->text->styleSheet());const auto text=colors.foreground==QColor(Qt::white)?colors.ink:QColor(Qt::white);state_->browse->setStyleSheet(QString("QPushButton {background:%1;color:%2;border:0;border-radius:17px;padding:0 20px;font-family:'Open Sans';font-size:13px;}").arg(colors.foreground.name(),text.name()));update();
}
void NativePeerQrGiftsPanel::setArtSource(NativeQrArtSource source){*state_->art=std::move(source);for(auto& tile:state_->tiles){tile.patterned=false;tile.background={};tile.patternCache.clear();}update();}
void NativePeerQrGiftsPanel::setSelected(std::optional<NativeQrThemeKey> key,bool animated){if(state_->selected==key)return;state_->selected=key;int index=-1;if(key)for(int i=0;i<int(state_->tiles.size());++i)if(state_->tiles[i].swatch.key.gift==key->gift){index=i;break;}NativeQrFieldGuard guard(state_->animated,1);state_->ring.select(index,animated?qr_gifts_source::anim::type::normal:qr_gifts_source::anim::type::instant,isVisible(),[weak=QPointer<NativePeerQrGiftsPanel>(this)]{if(weak)weak->update();});update();}
void NativePeerQrGiftsPanel::setAnimationsEnabled(bool enabled){setAnimationOptions(enabled,enabled);}
void NativePeerQrGiftsPanel::setAnimationOptions(bool interface,bool models){state_->animated=interface;state_->modelAnimated=models;if(isVisible()&&(interface||models))state_->timer.start();else state_->timer.stop();if(!interface)state_->sticker->setPixmap(desktop_assets::native_peer_qr_empty_frame(0,devicePixelRatioF()));update();}
void NativePeerQrGiftsPanel::showEvent(QShowEvent* event){QWidget::showEvent(event);if(state_->animated||state_->modelAnimated)state_->timer.start();}
void NativePeerQrGiftsPanel::hideEvent(QHideEvent* event){state_->timer.stop();QWidget::hideEvent(event);}
int NativePeerQrGiftsPanel::openHeight(int width)const{const auto cap=NativePeerQrColorsPanel::height_for_width(width);return state_->layout==qr_gifts_source::Layout::Loading||state_->layout==qr_gifts_source::Layout::Grid?cap:std::min(state_->contentHeight(width-2)+2,cap);}
void NativePeerQrGiftsPanel::relayout(){
    auto top=8;state_->sticker->move((width()-80)/2,top-state_->scroll);top+=84;state_->title->setGeometry(16,top-state_->scroll,std::max(0,width()-32),QFontMetrics(state_->title->font()).height());top+=state_->title->height()+2;const auto textWidth=std::max(0,std::min(width()-22,240));state_->text->setFixedWidth(textWidth);state_->text->setMinimumHeight(0);state_->text->setMaximumHeight(QWIDGETSIZE_MAX);state_->text->setFixedHeight(state_->text->heightForWidth(textWidth));state_->text->move((width()-textWidth)/2,top-state_->scroll);top+=state_->text->height();if(state_->browseShown){top+=10;state_->browse->setFixedWidth(QFontMetrics(state_->browse->font()).horizontalAdvance(state_->browse->text())+40);state_->browse->move((width()-state_->browse->width())/2,top-state_->scroll);top+=34;}state_->emptyHeight=top+12;
    const bool empty=state_->layout==qr_gifts_source::Layout::Empty;state_->sticker->setVisible(empty);state_->title->setVisible(empty);state_->text->setVisible(empty);state_->browse->setVisible(empty&&state_->browseShown);state_->error->setGeometry(16,16,std::max(0,width()-32),std::max(0,height()-32));state_->error->setVisible(!state_->error->text().isEmpty());state_->scroll=std::clamp(state_->scroll,0,std::max(0,state_->contentHeight(width())-height()));
}
void NativePeerQrGiftsPanel::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);relayout();checkLoadMore();}
void NativePeerQrGiftsPanel::scrollToSelected(){const auto index=state_->ring.selectedIndex();if(index<0)return;const auto rect=state_->tileRect(index,width());if(rect.top()<11)state_->scroll+=rect.top()-11;else if(rect.bottom()>height()-11)state_->scroll+=rect.bottom()-height()+11;relayout();update();checkLoadMore();}
void NativePeerQrGiftsPanel::checkLoadMore(){if(state_->layout!=qr_gifts_source::Layout::Grid||state_->complete||state_->loadNotified)return;if(state_->scroll+height()>=state_->contentHeight(width())-(state_->square(width())+9)){state_->loadNotified=true;const auto callback=loadMore;if(callback)callback();}}
void NativePeerQrGiftsPanel::paintEvent(QPaintEvent*){
    NativeQrFieldGuard guard(state_->animated,native_peer_qr_device_ratio(devicePixelRatioF()));QPainter p(this);native_peer_qr_source::PainterHighQualityEnabler hq(p);p.setClipPath(state_->panel->glassPath().translated(-QPointF(pos())));const auto now=Field::crl::now();
    const auto source=nativeQrGiftSource(state_->art);const auto margin=2*int(std::ceil(state_->square(width())+9));
    for(int i=0;i<int(state_->tiles.size());++i){auto& tile=state_->tiles[i];const auto rect=state_->tileRect(i,width());if(!rect.intersects(this->rect().adjusted(0,-margin,0,margin))){tile.model.reset();tile.pattern.reset();tile.background={};tile.patternCache.clear();tile.patterned=false;continue;}
        const auto& look=tile.swatch.appearance.gift;const auto repaint=[weak=QPointer<NativePeerQrGiftsPanel>(this)]{if(weak)weak->update();};if(!tile.model&&!look.model.isEmpty())tile.model=source.model(look.model,repaint);if(!tile.pattern&&!look.pattern.isEmpty())tile.pattern=source.pattern(look.pattern,repaint);
        const auto ratio=Field::style::DevicePixelRatio();if(tile.background.size()!=rect.size()*ratio||tile.background.devicePixelRatio()!=ratio){tile.background=qr_gifts_source::PrepareBackground(tile.swatch.appearance,rect.size());tile.patterned=false;}
        if(!tile.patterned&&tile.pattern&&tile.pattern->ready()){qr_gifts_source::PaintPattern(tile.background,tile.pattern.get(),tile.patternCache,look.patternColor);tile.patterned=true;}
        if(!rect.intersects(this->rect()))continue;p.drawImage(rect.topLeft(),tile.background);if(tile.model&&tile.model->ready()&&tile.model->width()>0){const auto box=.82*rect.height();p.save();p.translate(QRectF(rect).center()-QPointF(box,box)/2.);p.scale(box/tile.model->width(),box/tile.model->width());tile.model->paint(p,{.textColor=Qt::white,.now=now,.paused=!state_->modelAnimated||!state_->panel->toggled()});p.restore();}state_->ring.paint(p,i,rect,.9,tile.hairline,14.);
    }
}
void NativePeerQrGiftsPanel::mousePressEvent(QMouseEvent* event){if(!state_->panel->insideGlass(mapTo(state_->panel,event->position().toPoint()))){state_->pressed=-1;if(state_->panel->outsidePressed)state_->panel->outsidePressed();return;}if(event->button()==Qt::LeftButton&&state_->panel->toggled())state_->pressed=state_->at(event->position().toPoint(),width());}
void NativePeerQrGiftsPanel::mouseReleaseEvent(QMouseEvent* event){const auto pressed=std::exchange(state_->pressed,-1);if(event->button()==Qt::LeftButton&&pressed>=0&&state_->panel->toggled()&&state_->at(event->position().toPoint(),width())==pressed&&picked)picked(state_->tiles[pressed].swatch);}
void NativePeerQrGiftsPanel::mouseMoveEvent(QMouseEvent* event){setCursor(state_->at(event->position().toPoint(),width())>=0?Qt::PointingHandCursor:Qt::ArrowCursor);}
void NativePeerQrGiftsPanel::wheelEvent(QWheelEvent* event){const auto delta=event->pixelDelta().isNull()?event->angleDelta().y()/2:event->pixelDelta().y();state_->scroll=std::clamp(state_->scroll-delta,0,std::max(0,state_->contentHeight(width())-height()));relayout();update();checkLoadMore();event->accept();}

} // namespace telegram_like::client::app_desktop
