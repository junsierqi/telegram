// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "native_panel_animation.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace telegram_like::client::app_desktop {
namespace {
namespace anim {
using Shifted = quint64;
inline Shifted shifted(quint32 c) { return (c & 0xFFULL) | ((c & 0xFF00ULL) << 8) | ((c & 0xFF0000ULL) << 16) | ((c & 0xFF000000ULL) << 24); }
inline quint32 unshifted(Shifted c) { return ((c & 0xFF00ULL) >> 8) | ((c & 0xFF000000ULL) >> 16) | ((c & 0xFF0000000000ULL) >> 24) | ((c & 0xFF00000000000000ULL) >> 32); }
inline Shifted shifted(QColor c) { const auto alpha=quint64(c.alpha()+1);const auto packed=quint64(c.blue()) | (quint64(c.green())<<16) | (quint64(c.red())<<32) | (255ULL<<48);return ((packed*alpha)>>8)&0x00FF00FF00FF00FFULL; }
inline int interpolate(int a,int b,double ratio) { return int(std::lround(a+(b-a)*ratio)); }
inline double easeOutCirc(double delta,double dt) { const auto t=dt-1.;return delta*std::sqrt(1.-t*t); }
}
QImage colorizeImage(const QImage& mask,QColor color) {
    QImage result(mask.size(),QImage::Format_ARGB32_Premultiplied);result.setDevicePixelRatio(mask.devicePixelRatio());
    const auto pattern=anim::shifted(color);
    for(int y=0;y<mask.height();++y){auto* row=reinterpret_cast<quint32*>(result.scanLine(y));for(int x=0;x<mask.width();++x)row[x]=anim::unshifted(pattern*(quint64(qBlue(mask.pixel(x,y)))+1));}
    return result;
}
}

QImage native_panel_shadow_cache(int scale){
        QImage image(QSize(28,28)*scale,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(scale);image.fill(Qt::transparent);
        {QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(Qt::white);p.drawRoundedRect(QRectF(5,5,18,18),8,8);}
        const int width=image.width(),height=image.height(),radius=5*scale,divider=(radius+1)*(radius+1);QVector<int> middle(width*height);
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){int sum=0;for(int offset=-radius;offset<=radius;++offset)sum+=(radius+1-std::abs(offset))*qBlue(image.pixel(std::clamp(x+offset,0,width-1),y));middle[y*width+x]=sum/divider;}
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){int sum=0;for(int offset=-radius;offset<=radius;++offset)sum+=(radius+1-std::abs(offset))*middle[std::clamp(y+offset,0,height-1)*width+x];image.setPixel(x,y,qRgba(0,0,0,sum/divider));}
        {QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);p.setCompositionMode(QPainter::CompositionMode_DestinationOut);p.setPen(Qt::NoPen);p.setBrush(Qt::white);p.drawRoundedRect(QRectF(5,4,18,18),8,8);}
        return image;
    }

NativePanelAnimation::NativePanelAnimation(QColor background,int ratio,Origin origin,bool rtl):_fadeBg(background),_origin(origin) {
    _ratio=std::clamp(ratio,1,3);_rtl=rtl;
    _shadow.extend=QMargins(5,4,5,6)*_ratio;_shadow.cache=native_panel_shadow_cache(_ratio);
    _shadow.cornerL=13;_shadow.cornerT=12;_shadow.cornerR=13;_shadow.cornerB=14;_shadow.middle=2;_shadow.opacity256=64;
}

void NativeRoundShadowAnimation::start(int frameWidth, int frameHeight, double devicePixelRatio) {
	Q_ASSERT(!started());

	_frameWidth = frameWidth;
	_frameHeight = frameHeight;
	_frame = QImage(_frameWidth, _frameHeight, QImage::Format_ARGB32_Premultiplied);
	_frame.setDevicePixelRatio(devicePixelRatio);
	_frameIntsPerLine = (_frame.bytesPerLine() >> 2);
	_frameInts = reinterpret_cast<quint32*>(_frame.bits());
	_frameIntsPerLineAdded = _frameIntsPerLine - _frameWidth;
	Q_ASSERT(_frame.depth() == static_cast<int>(sizeof(quint32) << 3));
	Q_ASSERT(_frame.bytesPerLine() == (_frameIntsPerLine << 2));
	Q_ASSERT(_frameIntsPerLineAdded >= 0);
}

void NativeRoundShadowAnimation::setCornerMasks(
		const std::array<QImage, 4> &corners) {
	setCornerMask(_topLeft, corners[0]);
	setCornerMask(_topRight, corners[1]);
	setCornerMask(_bottomLeft, corners[2]);
	setCornerMask(_bottomRight, corners[3]);
}

void NativeRoundShadowAnimation::setCornerMask(Corner &corner, const QImage &image) {
	Q_ASSERT(!started());

	corner.image = image;
	if (corner.valid()) {
		corner.width = corner.image.width();
		corner.height = corner.image.height();
		corner.bytes = corner.image.constBits();
		corner.bytesPerPixel = (corner.image.depth() >> 3);
		corner.bytesPerLineAdded = corner.image.bytesPerLine() - corner.width * corner.bytesPerPixel;
		Q_ASSERT(corner.image.depth() == (corner.bytesPerPixel << 3));
		Q_ASSERT(corner.bytesPerLineAdded >= 0);
	} else {
		corner.width = corner.height = 0;
	}
}

void NativeRoundShadowAnimation::paintCorner(Corner &corner, int left, int top) {
	auto mask = corner.bytes;
	auto bytesPerPixel = corner.bytesPerPixel;
	auto bytesPerLineAdded = corner.bytesPerLineAdded;
	auto frameInts = _frameInts + top * _frameIntsPerLine + left;
	auto frameIntsPerLineAdd = _frameIntsPerLine - corner.width;
	for (auto y = 0; y != corner.height; ++y) {
		for (auto x = 0; x != corner.width; ++x) {
			auto alpha = static_cast<quint32>(*mask) + 1;
			*frameInts = anim::unshifted(anim::shifted(*frameInts) * alpha);
			++frameInts;
			mask += bytesPerPixel;
		}
		frameInts += frameIntsPerLineAdd;
		mask += bytesPerLineAdded;
	}
}

void NativeRoundShadowAnimation::paintShadow(int left, int top, int right, int bottom) {
	if (!_shadow.valid()) {
		return;
	}

	const auto ratio = _ratio;
	const auto cL = _shadow.cornerL * ratio;
	const auto cT = _shadow.cornerT * ratio;
	const auto cR = _shadow.cornerR * ratio;
	const auto cB = _shadow.cornerB * ratio;
	const auto mid = _shadow.middle * ratio;
	const auto srcR = cL + mid;
	const auto srcB = cT + mid;

	// Corners (1:1 from cache to frame, both in physical pixels).
	paintShadowTile(left, top, cL, cT, 0, 0, cL, cT);
	paintShadowTile(right - cR, top, cR, cT, srcR, 0, cR, cT);
	paintShadowTile(left, bottom - cB, cL, cB, 0, srcB, cL, cB);
	paintShadowTile(right - cR, bottom - cB, cR, cB, srcR, srcB, cR, cB);

	// Sides (stretched from the middle strip).
	paintShadowTile(left + cL, top, right - left - cL - cR, cT, cL, 0, mid, cT);
	paintShadowTile(left + cL, bottom - cB, right - left - cL - cR, cB, cL, srcB, mid, cB);
	paintShadowTile(left, top + cT, cL, bottom - top - cT - cB, 0, cT, cL, mid);
	paintShadowTile(right - cR, top + cT, cR, bottom - top - cT - cB, srcR, cT, cR, mid);
}

void NativeRoundShadowAnimation::paintShadowTile(
		int dstX,
		int dstY,
		int dstW,
		int dstH,
		int srcX,
		int srcY,
		int srcW,
		int srcH) {
	if (dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0) {
		return;
	}

	const auto imageInts = reinterpret_cast<const quint32*>(
		_shadow.cache.constBits());
	const auto imageIntsPerLine = (_shadow.cache.bytesPerLine() >> 2);

	// Clamp destination to frame bounds.
	auto sx0 = srcX, sy0 = srcY;
	if (dstX < 0) {
		sx0 += (-dstX * srcW) / dstW;
		srcW -= (-dstX * srcW) / dstW;
		dstW += dstX;
		dstX = 0;
	}
	if (dstY < 0) {
		sy0 += (-dstY * srcH) / dstH;
		srcH -= (-dstY * srcH) / dstH;
		dstH += dstY;
		dstY = 0;
	}
	if (dstX + dstW > _frameWidth) {
		dstW = _frameWidth - dstX;
	}
	if (dstY + dstH > _frameHeight) {
		dstH = _frameHeight - dstY;
	}
	if (dstW <= 0 || dstH <= 0) {
		return;
	}

	const auto opacityScale = _shadow.opacity256;
	auto frameRow = _frameInts + dstY * _frameIntsPerLine + dstX;
	for (auto y = 0; y != dstH; ++y) {
		const auto srcRow = sy0 + (y * srcH) / dstH;
		const auto imageRow = imageInts + srcRow * imageIntsPerLine;
		for (auto x = 0; x != dstW; ++x) {
			const auto srcCol = sx0 + (x * srcW) / dstW;
			const auto shadowPixel = imageRow[srcCol];
			const auto source = frameRow[x];
			const auto shadowAlpha = (std::max(
				_frameAlpha - int(source >> 24),
				0) * opacityScale) >> 8;
			frameRow[x] = anim::unshifted(
				anim::shifted(source) * 256
				+ anim::shifted(shadowPixel) * shadowAlpha);
		}
		frameRow += _frameIntsPerLine;
	}
}

void NativePanelAnimation::setFinalImage(
		QImage &&finalImage,
		QRect inner,
		int cornerRadius) {
	Q_ASSERT(!started());

	_cornerRadius = cornerRadius;

	const auto pixelRatio = _ratio;
	_finalImage = QPixmap::fromImage(
		std::move(finalImage).convertToFormat(
			QImage::Format_ARGB32_Premultiplied));

	Q_ASSERT(!_finalImage.isNull());
	_finalWidth = _finalImage.width();
	_finalHeight = _finalImage.height();
	Q_ASSERT(!(_finalWidth % pixelRatio));
	Q_ASSERT(!(_finalHeight % pixelRatio));
	_finalInnerLeft = inner.x();
	_finalInnerTop = inner.y();
	_finalInnerWidth = inner.width();
	_finalInnerHeight = inner.height();
	Q_ASSERT(!(_finalInnerLeft % pixelRatio));
	Q_ASSERT(!(_finalInnerTop % pixelRatio));
	Q_ASSERT(!(_finalInnerWidth % pixelRatio));
	Q_ASSERT(!(_finalInnerHeight % pixelRatio));
	_finalInnerRight = _finalInnerLeft + _finalInnerWidth;
	_finalInnerBottom = _finalInnerTop + _finalInnerHeight;
	Q_ASSERT(QRect(0, 0, _finalWidth, _finalHeight).contains(inner));

	setStartWidth();
	setStartHeight();
	setStartAlpha();
	setStartFadeTop();
	createFadeMask();
	setWidthDuration();
	setHeightDuration();
	setAlphaDuration();
	if (!_skipShadow) {
		// The constructor prepares the source BoxShadow grid.
	} else {
		_shadow.cache = {};
	}

	auto checkCorner = [this, inner](Corner &corner) {
		if (!corner.valid()) return;
		if ((_startWidth >= 0 && _startWidth < _finalWidth)
			|| (_startHeight >= 0 && _startHeight < _finalHeight)) {
			Q_ASSERT(corner.width <= inner.width());
			Q_ASSERT(corner.height <= inner.height());
		}
	};
	checkCorner(_topLeft);
	checkCorner(_topRight);
	checkCorner(_bottomLeft);
	checkCorner(_bottomRight);
}

void NativePanelAnimation::setStartWidth() {
	_startWidth = int(std::lround(.5 * _finalInnerWidth));
	if (_startWidth >= 0) Q_ASSERT(_startWidth <= _finalInnerWidth);
}

void NativePanelAnimation::setStartHeight() {
	_startHeight = int(std::lround(.3 * _finalInnerHeight));
	if (_startHeight >= 0) Q_ASSERT(_startHeight <= _finalInnerHeight);
}

void NativePanelAnimation::setStartAlpha() {
	_startAlpha = int(std::lround(.2 * 255));
	Q_ASSERT(_startAlpha >= 0 && _startAlpha < 256);
}

void NativePanelAnimation::setStartFadeTop() {
	const auto fadeTop = 0. * _finalInnerHeight;
	_startFadeTop = int(std::lround(fadeTop));
}

void NativePanelAnimation::createFadeMask() {
	const auto fadeHeight = _finalImage.height() * .2;
	auto resultHeight = int(std::lround(fadeHeight));
	if (auto remove = (resultHeight % _ratio)) {
		resultHeight -= remove;
	}
	auto finalAlpha = int(std::lround(1. * 255));
	Q_ASSERT(finalAlpha >= 0 && finalAlpha < 256);
	auto result = QImage(_ratio, resultHeight, QImage::Format_ARGB32_Premultiplied);
	auto ints = reinterpret_cast<quint32*>(result.bits());
	auto intsPerLineAdded = (result.bytesPerLine() >> 2) - _ratio;
	auto up = (_origin == NativePanelAnimation::Origin::BottomLeft || _origin == NativePanelAnimation::Origin::BottomRight);
	auto from = up ? resultHeight : 0, to = resultHeight - from, delta = up ? -1 : 1;
	auto fadeFirstAlpha = up ? (finalAlpha + 1) : 1;
	auto fadeLastAlpha = up ? 1 : (finalAlpha + 1);
	_fadeFirst = QBrush(QColor(_fadeBg.red(), _fadeBg.green(), _fadeBg.blue(), (_fadeBg.alpha() * fadeFirstAlpha) >> 8));
	_fadeLast = QBrush(QColor(_fadeBg.red(), _fadeBg.green(), _fadeBg.blue(), (_fadeBg.alpha() * fadeLastAlpha) >> 8));
	for (auto y = from; y != to; y += delta) {
		auto alpha = static_cast<quint32>(finalAlpha * y) / resultHeight;
		auto value = (0xFFU << 24) | (alpha << 16) | (alpha << 8) | alpha;
		for (auto x = 0; x != _ratio; ++x) {
			*ints++ = value;
		}
		ints += intsPerLineAdded;
	}
	_fadeMask = QPixmap::fromImage(colorizeImage(result, _fadeBg));
	_fadeHeight = _fadeMask.height();
}

void NativePanelAnimation::setSkipShadow(bool skipShadow) {
	Q_ASSERT(!started());
	_skipShadow = skipShadow;
}

void NativePanelAnimation::setWidthDuration() {
	_widthDuration = .6;
	Q_ASSERT(_widthDuration >= 0.);
	Q_ASSERT(_widthDuration <= 1.);
}

void NativePanelAnimation::setHeightDuration() {
	Q_ASSERT(!started());
	_heightDuration = .9;
	Q_ASSERT(_heightDuration >= 0.);
	Q_ASSERT(_heightDuration <= 1.);
}

void NativePanelAnimation::setAlphaDuration() {
	Q_ASSERT(!started());
	_alphaDuration = .3;
	Q_ASSERT(_alphaDuration >= 0.);
	Q_ASSERT(_alphaDuration <= 1.);
}

void NativePanelAnimation::start() {
	Q_ASSERT(!_finalImage.isNull());
	NativeRoundShadowAnimation::start(_finalWidth, _finalHeight, _finalImage.devicePixelRatio());
	auto checkCorner = [this](const Corner &corner) {
		if (!corner.valid()) return;
		if (_startWidth >= 0) Q_ASSERT(corner.width <= _startWidth);
		if (_startHeight >= 0) Q_ASSERT(corner.height <= _startHeight);
		Q_ASSERT(corner.width <= _finalInnerWidth);
		Q_ASSERT(corner.height <= _finalInnerHeight);
	};
	checkCorner(_topLeft);
	checkCorner(_topRight);
	checkCorner(_bottomLeft);
	checkCorner(_bottomRight);
}

auto NativePanelAnimation::computeState(double dt, double opacity) const
-> PaintState {
	auto &transition = anim::easeOutCirc;
	if (dt < _alphaDuration) {
		opacity *= transition(1., dt / _alphaDuration);
	}
	const auto widthProgress = (_startWidth < 0 || dt >= _widthDuration)
		? 1.
		: transition(1., dt / _widthDuration);
	const auto heightProgress = (_startHeight < 0 || dt >= _heightDuration)
		? 1.
		: transition(1., dt / _heightDuration);
	const auto frameWidth = (widthProgress < 1.)
		? anim::interpolate(_startWidth, _finalInnerWidth, widthProgress)
		: _finalInnerWidth;
	const auto frameHeight = (heightProgress < 1.)
		? anim::interpolate(_startHeight, _finalInnerHeight, heightProgress)
		: _finalInnerHeight;
	const auto ratio = _ratio;
	return {
		.opacity = opacity,
		.widthProgress = widthProgress,
		.heightProgress = heightProgress,
		.fade = transition(1., dt),
		.width = frameWidth / ratio,
		.height = frameHeight / ratio,
	};
}

auto NativePanelAnimation::paintFrame(
	QPainter &p,
	int x,
	int y,
	int outerWidth,
	double dt,
	double opacity)
-> PaintState {
	Q_ASSERT(started());
	Q_ASSERT(dt >= 0.);

	const auto pixelRatio = _ratio;

	const auto state = computeState(dt, opacity);
	opacity = state.opacity;
	_frameAlpha = anim::interpolate(1, 256, opacity);
	const auto frameWidth = state.width * pixelRatio;
	const auto frameHeight = state.height * pixelRatio;
	auto frameLeft = (_origin == Origin::TopLeft || _origin == Origin::BottomLeft) ? _finalInnerLeft : (_finalInnerRight - frameWidth);
	auto frameTop = (_origin == Origin::TopLeft || _origin == Origin::TopRight) ? _finalInnerTop : (_finalInnerBottom - frameHeight);
	auto frameRight = frameLeft + frameWidth;
	auto frameBottom = frameTop + frameHeight;

	auto fadeTop = (_fadeHeight > 0) ? std::clamp(anim::interpolate(_startFadeTop, _finalInnerHeight, state.fade), 0, frameHeight) : frameHeight;
	if (auto decrease = (fadeTop % pixelRatio)) {
		fadeTop -= decrease;
	}
	auto fadeBottom = (fadeTop < frameHeight) ? std::min(fadeTop + _fadeHeight, frameHeight) : frameHeight;
	auto fadeSkipLines = 0;
	if (_origin == Origin::BottomLeft || _origin == Origin::BottomRight) {
		fadeTop = frameHeight - fadeTop;
		fadeBottom = frameHeight - fadeBottom;
		std::swap(fadeTop, fadeBottom);
		fadeSkipLines = fadeTop + _fadeHeight - fadeBottom;
	}
	fadeTop += frameTop;
	fadeBottom += frameTop;

	if (opacity < 1.) {
		_frame.fill(Qt::transparent);
	}
	{
		QPainter p(&_frame);
		p.setOpacity(opacity);
		auto painterFrameLeft = frameLeft / pixelRatio;
		auto painterFrameTop = frameTop / pixelRatio;
		auto painterFadeBottom = fadeBottom / pixelRatio;
		p.drawPixmap(painterFrameLeft, painterFrameTop, _finalImage, frameLeft, frameTop, frameWidth, frameHeight);
		if (_fadeHeight) {
			if (frameTop != fadeTop) {
				p.fillRect(painterFrameLeft, painterFrameTop, frameWidth, fadeTop - frameTop, _fadeFirst);
			}
			if (fadeTop != fadeBottom) {
				auto painterFadeTop = fadeTop / pixelRatio;
				auto painterFrameWidth = frameWidth / pixelRatio;
				p.drawPixmap(painterFrameLeft, painterFadeTop, painterFrameWidth, painterFadeBottom - painterFadeTop, _fadeMask, 0, fadeSkipLines, pixelRatio, fadeBottom - fadeTop);
			}
			if (fadeBottom != frameBottom) {
				p.fillRect(painterFrameLeft, painterFadeBottom, frameWidth, frameBottom - fadeBottom, _fadeLast);
			}
		}
	}

	// Draw corners
	paintCorner(_topLeft, frameLeft, frameTop);
	paintCorner(_topRight, frameRight - _topRight.width, frameTop);
	paintCorner(_bottomLeft, frameLeft, frameBottom - _bottomLeft.height);
	paintCorner(_bottomRight, frameRight - _bottomRight.width, frameBottom - _bottomRight.height);

	// Draw shadow upon the transparent
	auto outerLeft = frameLeft;
	auto outerTop = frameTop;
	auto outerRight = frameRight;
	auto outerBottom = frameBottom;
	if (_shadow.valid()) {
		outerLeft -= _shadow.extend.left();
		outerTop -= _shadow.extend.top();
		outerRight += _shadow.extend.right();
		outerBottom += _shadow.extend.bottom();
	}
	if (pixelRatio > 1) {
		if (auto skipLeft = (outerLeft % pixelRatio)) {
			outerLeft -= skipLeft;
		}
		if (auto skipTop = (outerTop % pixelRatio)) {
			outerTop -= skipTop;
		}
		if (auto skipRight = (outerRight % pixelRatio)) {
			outerRight += (pixelRatio - skipRight);
		}
		if (auto skipBottom = (outerBottom % pixelRatio)) {
			outerBottom += (pixelRatio - skipBottom);
		}
	}

	// The shadow extent may exceed the widget padding, never paint outside.
	const auto shadowLeft = outerLeft;
	const auto shadowTop = outerTop;
	const auto shadowRight = outerRight;
	const auto shadowBottom = outerBottom;
	outerLeft = std::max(outerLeft, 0);
	outerTop = std::max(outerTop, 0);
	outerRight = std::min(outerRight, _frameWidth);
	outerBottom = std::min(outerBottom, _frameHeight);

	if (opacity == 1.) {
		// Fill above the frame top with transparent.
		auto fillTopInts = (_frameInts + outerTop * _frameIntsPerLine + outerLeft);
		auto fillWidth = (outerRight - outerLeft) * sizeof(quint32);
		for (auto fillTop = frameTop - outerTop; fillTop != 0; --fillTop) {
			memset(fillTopInts, 0, fillWidth);
			fillTopInts += _frameIntsPerLine;
		}

		// Fill to the left and to the right of the frame with transparent.
		auto fillLeft = (frameLeft - outerLeft) * sizeof(quint32);
		auto fillRight = (outerRight - frameRight) * sizeof(quint32);
		if (fillLeft || fillRight) {
			auto fillInts = _frameInts + frameTop * _frameIntsPerLine;
			for (auto y = frameTop; y != frameBottom; ++y) {
				memset(fillInts + outerLeft, 0, fillLeft);
				memset(fillInts + frameRight, 0, fillRight);
				fillInts += _frameIntsPerLine;
			}
		}

		// Fill below the frame bottom with transparent.
		auto fillBottomInts = (_frameInts + frameBottom * _frameIntsPerLine + outerLeft);
		for (auto fillBottom = outerBottom - frameBottom; fillBottom != 0; --fillBottom) {
			memset(fillBottomInts, 0, fillWidth);
			fillBottomInts += _frameIntsPerLine;
		}
	}

	if (_shadow.valid()) {
		paintShadow(shadowLeft, shadowTop, shadowRight, shadowBottom);
	}

	// Debug
	//frameInts = _frameInts;
	//auto pattern = anim::shifted((static_cast<quint32>(0xFF) << 24) | (static_cast<quint32>(0xFF) << 16) | (static_cast<quint32>(0xFF) << 8) | static_cast<quint32>(0xFF));
	//for (auto y = 0; y != _finalHeight; ++y) {
	//	for (auto x = 0; x != _finalWidth; ++x) {
	//		auto source = *frameInts;
	//		auto sourceAlpha = (source >> 24);
	//		*frameInts = anim::unshifted(anim::shifted(source) * 256 + pattern * (256 - sourceAlpha));
	//		++frameInts;
	//	}
	//	frameInts += _frameIntsPerLineAdded;
	//}

	p.drawImage(QPoint(_rtl ? outerWidth - x - (outerLeft / pixelRatio) : x + (outerLeft / pixelRatio), y + (outerTop / pixelRatio)), _frame, QRect(outerLeft, outerTop, outerRight - outerLeft, outerBottom - outerTop));

	return state;
}

} // namespace telegram_like::client::app_desktop
