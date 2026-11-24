// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#pragma once

#include <QImage>
#include <QPixmap>
#include <QBrush>
#include <QMargins>
#include <QPainter>
#include <array>

namespace telegram_like::client::app_desktop {

[[nodiscard]] QImage native_panel_shadow_cache(int ratio);

class NativeRoundShadowAnimation {
public:
	void setCornerMasks(const std::array<QImage, 4> &corners);

protected:
	void start(int frameWidth, int frameHeight, double devicePixelRatio);
	int _ratio = 1;
	bool _rtl = false;

	bool started() const {
		return !_frame.isNull();
	}

	struct Corner {
		QImage image;
		int width = 0;
		int height = 0;
		const uchar *bytes = nullptr;
		int bytesPerPixel = 0;
		int bytesPerLineAdded = 0;

		bool valid() const {
			return !image.isNull();
		}
	};
	void setCornerMask(Corner &corner, const QImage &image);
	void paintCorner(Corner &corner, int left, int top);

	struct Shadow {
		QMargins extend;
		QImage cache;
		int cornerL = 0;
		int cornerT = 0;
		int cornerR = 0;
		int cornerB = 0;
		int middle = 0;
		int opacity256 = 256;

		bool valid() const {
			return !cache.isNull();
		}
	};
	void paintShadow(int left, int top, int right, int bottom);
	void paintShadowTile(
		int dstX, int dstY, int dstW, int dstH,
		int srcX, int srcY, int srcW, int srcH);

	Shadow _shadow;

	Corner _topLeft;
	Corner _topRight;
	Corner _bottomLeft;
	Corner _bottomRight;

	QImage _frame;
	quint32 *_frameInts = nullptr;
	int _frameWidth = 0;
	int _frameHeight = 0;
	int _frameAlpha = 0; // recounted each getFrame()
	int _frameIntsPerLine = 0;
	int _frameIntsPerLineAdded = 0;

};

class NativePanelAnimation : public NativeRoundShadowAnimation {
public:
	enum class Origin {
		TopLeft,
		TopRight,
		BottomLeft,
		BottomRight,
	};
	NativePanelAnimation(QColor background, int ratio, Origin origin = Origin::BottomRight, bool rtl = false);

	struct PaintState {
		double opacity = 0.;
		double widthProgress = 0.;
		double heightProgress = 0.;
		double fade = 0.;
		int width = 0;
		int height = 0;
	};

	void setFinalImage(QImage &&finalImage, QRect inner, int cornerRadius);
	void setSkipShadow(bool skipShadow);

	void start();
	[[nodiscard]] PaintState computeState(double dt, double opacity) const;
	PaintState paintFrame(
		QPainter &p,
		int x,
		int y,
		int outerWidth,
		double dt,
		double opacity);

private:
	void setStartWidth();
	void setStartHeight();
	void setStartAlpha();
	void setStartFadeTop();
	void createFadeMask();
	void setWidthDuration();
	void setHeightDuration();
	void setAlphaDuration();

	QColor _fadeBg;
	Origin _origin = Origin::TopLeft;

	QPixmap _finalImage;
	int _finalWidth = 0;
	int _finalHeight = 0;
	int _finalInnerLeft = 0;
	int _finalInnerTop = 0;
	int _finalInnerRight = 0;
	int _finalInnerBottom = 0;
	int _finalInnerWidth = 0;
	int _finalInnerHeight = 0;

	int _cornerRadius = 0;
	bool _skipShadow = false;
	int _startWidth = -1;
	int _startHeight = -1;
	int _startAlpha = 0;

	int _startFadeTop = 0;
	QPixmap _fadeMask;
	int _fadeHeight = 0;
	QBrush _fadeFirst, _fadeLast;

	double _widthDuration = 1.;
	double _heightDuration = 1.;
	double _alphaDuration = 1.;

};

} // namespace telegram_like::client::app_desktop
