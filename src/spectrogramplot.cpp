/*
 *  Copyright (C) 2015, Mike Walters <mike@flomp.net>
 *
 *  This file is part of inspectrum.
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "spectrogramplot.h"

#include <QApplication>
#include <QCursor>
#include <QUuid>
#include <QDebug>
#include <QElapsedTimer>
#include <QPainter>
#include <QPaintEvent>
#include <QPixmapCache>
#include <QRect>
#include <liquid/liquid.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <cstdlib>
#include <limits>
#include "util.h"


SpectrogramPlot::SpectrogramPlot(std::shared_ptr<SampleSource<std::complex<float>>> src) : Plot(src), inputSource(src), fftSize(512), tuner(fftSize, this)
{
    freqZoomLevel = 1;
    setFFTSize(fftSize);
    zoomLevel = 1;
    powerMax = 0.0f;
    powerMin = -50.0f;
    sampleRate = 0;
    frequencyScaleEnabled = false;
    sigmfAnnotationsEnabled = true;

    for (int i = 0; i < 256; i++) {
        float p = (float)i / 256;
        colormap[i] = QColor::fromHsvF(p * 0.83f, 1.0, 1.0 - p).rgba();
    }

    tunerTransform = std::make_shared<TunerTransform>(src);
    connect(&tuner, &Tuner::tunerMoved, this, &SpectrogramPlot::tunerMoved);
}

void SpectrogramPlot::invalidateEvent()
{
    // HACK: this makes sure we update the height for real signals (as InputSource is passed here before the file is opened)
    setFFTSize(fftSize);

    pixmapCache.clear();
    fftCache.clear();
    emit repaint();
}

void SpectrogramPlot::paintFront(QPainter &painter, QRect &rect, range_t<size_t> sampleRange)
{
    if (tunerEnabled())
        tuner.paintFront(painter, rect, sampleRange);

    if (frequencyScaleEnabled)
        paintFrequencyScale(painter, rect);

    if (sigmfAnnotationsEnabled)
        paintAnnotations(painter, rect, sampleRange);
}

static QString formatFrequencyLabel(double hz)
{
    double absHz = std::abs(hz);
    if (absHz >= 1e9)
        return QString::asprintf("%.6f GHz", hz / 1e9);
    if (absHz >= 1e6)
        return QString::asprintf("%.6f MHz", hz / 1e6);
    if (absHz >= 1e3)
        return QString::asprintf("%.3f kHz", hz / 1e3);
    return QString::asprintf("%.1f Hz", hz);
}

static QString formatRelativeFrequencyLabel(uint64_t tick, uint64_t tickStep, bool negative)
{
    const QString sign = negative ? "-" : " ";
    if (tickStep % 1000000000 == 0) {
        return QString("%1%2 GHz").arg(sign).arg(tick / 1000000000);
    } else if (tickStep % 1000000 == 0) {
        return QString("%1%2 MHz").arg(sign).arg(tick / 1000000);
    } else if (tickStep % 1000 == 0) {
        return QString("%1%2 kHz").arg(sign).arg(tick / 1000);
    }
    return QString("%1%2 Hz").arg(sign).arg(tick);
}

void SpectrogramPlot::paintFrequencyScale(QPainter &painter, QRect &rect)
{
    if (sampleRate == 0) {
        return;
    }

    if (sampleRate / 2 > UINT64_MAX) {
        return;
    }

    // At which pixel is F_+sampleRate/2
    int y = rect.y();

    int plotHeight = rect.height();
    if (inputSource->realSignal())
        plotHeight *= 2;

    double bwPerPixel = (double)sampleRate / plotHeight;
    int tickHeight = 50;

    uint64_t bwPerTick = 10 * pow(10, floor(log(bwPerPixel * tickHeight) / log(10)));

    if (bwPerTick < 1) {
        return;
    }

    painter.save();

    QPen pen(Qt::white, 1, Qt::SolidLine);
    painter.setPen(pen);
    QFontMetrics fm(painter.font());

    const double centerFrequency = inputSource->getFrequency();
    const bool useAbsoluteFrequency = centerFrequency != 0.0;

    uint64_t tick = 0;

    while (tick <= sampleRate / 2) {

        int tickpy = plotHeight / 2 - tick / bwPerPixel + y;
        int tickny = plotHeight / 2 + tick / bwPerPixel + y;

        if (!inputSource->realSignal())
            painter.drawLine(0, tickny, 30, tickny);
        painter.drawLine(0, tickpy, 30, tickpy);

        if (useAbsoluteFrequency && tick == 0) {
            painter.drawText(5, tickpy + 15, formatFrequencyLabel(centerFrequency));
        } else if (tick != 0) {
            if (useAbsoluteFrequency) {
                if (!inputSource->realSignal())
                    painter.drawText(5, tickny - 5, formatFrequencyLabel(centerFrequency - tick));
                painter.drawText(5, tickpy + 15, formatFrequencyLabel(centerFrequency + tick));
            } else {
                if (!inputSource->realSignal())
                    painter.drawText(5, tickny - 5, formatRelativeFrequencyLabel(tick, bwPerTick, true));
                painter.drawText(5, tickpy + 15, formatRelativeFrequencyLabel(tick, bwPerTick, false));
            }
        }

        tick += bwPerTick;
    }

    // Draw small ticks
    bwPerTick /= 10;

    if (bwPerTick >= 1 ) {
        tick = 0;
        while (tick <= sampleRate / 2) {

            int tickpy = plotHeight / 2 - tick / bwPerPixel + y;
            int tickny = plotHeight / 2 + tick / bwPerPixel + y;

            if (!inputSource->realSignal())
                painter.drawLine(0, tickny, 3, tickny);
            painter.drawLine(0, tickpy, 3, tickpy);

            tick += bwPerTick;
        }
    }
    painter.restore();
}

void SpectrogramPlot::paintAnnotations(QPainter &painter, QRect &rect, range_t<size_t> sampleRange)
{
    // Pixel (from the top) at which 0 Hz sits
    int zero = rect.y() + rect.height() / 2;
    annotationPixelOffsetY = rect.y();
    annotationRectHeight = rect.height();
    annotationRectWidth = rect.width();
    annotationSampleRangeMin = sampleRange.minimum;

    painter.save();
    QPen pen(Qt::white, 1, Qt::SolidLine);
    painter.setPen(pen);
    QFontMetrics fm(painter.font());

    visibleAnnotationLocations.clear();

    for (int i = 0; i < inputSource->annotationList.size(); i++) {
        Annotation a = inputSource->annotationList.at(i);

        size_t labelLength = fm.boundingRect(a.label).width() * getStride();

        // Check if:
        //  (1) End of annotation (might be maximum, or end of label text) is still visible in time
        //  (2) Part of the annotation is already visible in time
        //
        // Currently there is no check if the annotation is visible in frequency. This is a
        // possible performance improvement
        //
        size_t start = a.sampleRange.minimum;
        size_t end = std::max(a.sampleRange.minimum + labelLength, a.sampleRange.maximum);

        if(start <= sampleRange.maximum && end >= sampleRange.minimum) {

            int x = (a.sampleRange.minimum - sampleRange.minimum) / getStride();
            int width = (a.sampleRange.maximum - a.sampleRange.minimum) / getStride();
            int y, height;
            if (a.hasFrequencyRange) {
                double frequency = a.frequencyRange.maximum - inputSource->getFrequency();
                y = zero - frequency / sampleRate * rect.height();
                height = (a.frequencyRange.maximum - a.frequencyRange.minimum) / sampleRate * rect.height();
            } else {
                y = rect.y();
                height = rect.height();
            }

            const bool selected = annotationEditMode && (i == selectedAnnotationIndex);

            // Draw the label 2 pixels above the box
            painter.drawText(x, y - 2, a.label);
            if (selected) {
                painter.setPen(QPen(Qt::yellow, 2, Qt::SolidLine));
                painter.drawRect(x, y, width, height);
                paintAnnotationHandles(painter, x, y, width, height);
                painter.setPen(pen);
            } else {
                painter.drawRect(x, y, width, height);
            }

            visibleAnnotationLocations.emplace_back(a, i, x, y, width, height);
        }
    }

    if (annotationCreating) {
        const AnnotationRegion &r = annotationCreateRegion;
        painter.setPen(QPen(Qt::yellow, 1, Qt::DashLine));
        painter.drawRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
    }

    painter.restore();
}

void SpectrogramPlot::paintAnnotationHandles(QPainter &painter, int x, int y, int width, int height)
{
    const int s = 3;
    const int xs[3] = {x, x + width / 2, x + width};
    const int ys[3] = {y, y + height / 2, y + height};
    painter.save();
    painter.setBrush(Qt::yellow);
    painter.setPen(Qt::NoPen);
    for (int iy = 0; iy < 3; iy++) {
        for (int ix = 0; ix < 3; ix++) {
            if (ix == 1 && iy == 1)
                continue; // skip centre
            painter.drawRect(xs[ix] - s, ys[iy] - s, 2 * s, 2 * s);
        }
    }
    painter.restore();
}

QString *SpectrogramPlot::mouseAnnotationComment(const QMouseEvent *event) {
    auto pos = event->pos();
    int mouse_x = pos.x();
    int mouse_y = pos.y();

    for (auto& a : visibleAnnotationLocations) {
        if (!a.annotation.comment.isEmpty() && a.isInside(mouse_x, mouse_y)) {
            return &a.annotation.comment;
        }
    }
    return nullptr;
}

void SpectrogramPlot::paintMid(QPainter &painter, QRect &rect, range_t<size_t> sampleRange)
{
    if (!inputSource || inputSource->count() == 0)
        return;

    size_t sampleOffset = sampleRange.minimum % (getStride() * linesPerTile());
    size_t tileID = sampleRange.minimum - sampleOffset;
    int xoffset = sampleOffset / getStride();

    // Source tiles hold the raw FFT bins (spectrogramHeight() rows); the
    // destination is height() tall, so drawPixmap scales vertically by the
    // frequency zoom level.
    int srcHeight = spectrogramHeight();

    // Paint first (possibly partial) tile
    painter.drawPixmap(QRect(rect.left(), rect.y(), linesPerTile() - xoffset, height()), *getPixmapTile(tileID), QRect(xoffset, 0, linesPerTile() - xoffset, srcHeight));
    tileID += getStride() * linesPerTile();

    // Paint remaining tiles
    for (int x = linesPerTile() - xoffset; x < rect.right(); x += linesPerTile()) {
        // TODO: don't draw past rect.right()
        // TODO: handle partial final tile
        painter.drawPixmap(QRect(x, rect.y(), linesPerTile(), height()), *getPixmapTile(tileID), QRect(0, 0, linesPerTile(), srcHeight));
        tileID += getStride() * linesPerTile();
    }
}

bool SpectrogramPlot::getMouseFrequencyPower(int localY, size_t sample, double &frequency, float &power)
{
    if (!inputSource || inputSource->count() == 0 || sampleRate == 0)
        return false;

    int plotHeight = height();
    if (localY < 0 || localY >= plotHeight)
        return false;

    // Map the (vertically zoomed) display row back to a row of the underlying
    // spectrogram bitmap, then to an FFT bin. The bitmap is laid out top-down
    // in getPixmapTile() as image row (fftSize - 1 - bin), so invert that here.
    int specHeight = spectrogramHeight();
    int row = clamp((int)((int64_t)localY * specHeight / plotHeight), 0, specHeight - 1);
    int fftBin = fftSize - 1 - row;

    double freqOffset = (double)(fftBin - fftSize / 2) * sampleRate / fftSize;
    frequency = inputSource->getFrequency() + freqOffset;

    size_t strideLen = (size_t)getStride() * linesPerTile();
    size_t tileID = sample - (sample % strideLen);
    size_t lineInTile = (sample % strideLen) / getStride();
    float *tile = getFFTTile(tileID);
    power = tile[lineInTile * fftSize + fftBin];
    return true;
}

QPixmap* SpectrogramPlot::getPixmapTile(size_t tile)
{
    QPixmap *obj = pixmapCache.object(TileCacheKey(fftSize, zoomLevel, tile));
    if (obj != 0)
        return obj;

    float *fftTile = getFFTTile(tile);
    obj = new QPixmap(linesPerTile(), fftSize);
    QImage image(linesPerTile(), fftSize, QImage::Format_RGB32);
    float powerRange = -1.0f / std::abs(int(powerMin - powerMax));
    for (int y = 0; y < fftSize; y++) {
        auto scanLine = (QRgb*)image.scanLine(fftSize - y - 1);
        for (int x = 0; x < linesPerTile(); x++) {
            float *fftLine = &fftTile[x * fftSize];
            float normPower = (fftLine[y] - powerMax) * powerRange;
            normPower = clamp(normPower, 0.0f, 1.0f);

            scanLine[x] = colormap[(uint8_t)(normPower * (256 - 1))];
        }
    }
    obj->convertFromImage(image);
    pixmapCache.insert(TileCacheKey(fftSize, zoomLevel, tile), obj);
    return obj;
}

float* SpectrogramPlot::getFFTTile(size_t tile)
{
    std::array<float, tileSize>* obj = fftCache.object(TileCacheKey(fftSize, zoomLevel, tile));
    if (obj != nullptr)
        return obj->data();

    std::array<float, tileSize>* destStorage = new std::array<float, tileSize>;
    float *ptr = destStorage->data();
    size_t sample = tile;
    while ((ptr - destStorage->data()) < tileSize) {
        getLine(ptr, sample);
        sample += getStride();
        ptr += fftSize;
    }
    fftCache.insert(TileCacheKey(fftSize, zoomLevel, tile), destStorage);
    return destStorage->data();
}

void SpectrogramPlot::getLine(float *dest, size_t sample)
{
    if (inputSource && fft) {
        // Make sample be the midpoint of the FFT, unless this takes us
        // past the beginning of the inputSource (if we remove the
        // std::max(·, 0), then an ugly red bar appears at the beginning
        // of the spectrogram with large zooms and FFT sizes).
        const auto first_sample = std::max(static_cast<ssize_t>(sample) - fftSize / 2,
                        static_cast<ssize_t>(0));
        auto buffer = inputSource->getSamples(first_sample, fftSize);
        if (buffer == nullptr) {
            auto neg_infinity = -1 * std::numeric_limits<float>::infinity();
            for (int i = 0; i < fftSize; i++, dest++)
                *dest = neg_infinity;
            return;
        }

        for (int i = 0; i < fftSize; i++) {
            buffer[i] *= window[i];
        }

        fft->process(buffer.get(), buffer.get());
        const float invFFTSize = 1.0f / fftSize;
        const float logMultiplier = 10.0f / log2f(10.0f);
        for (int i = 0; i < fftSize; i++) {
            // Start from the middle of the FFTW array and wrap
            // to rearrange the data
            int k = i ^ (fftSize >> 1);
            auto s = buffer[k] * invFFTSize;
            float power = s.real() * s.real() + s.imag() * s.imag();
            float logPower = log2f(power) * logMultiplier;
            *dest = logPower;
            dest++;
        }
    }
}

int SpectrogramPlot::getStride()
{
    return fftSize / zoomLevel;
}

float SpectrogramPlot::getTunerPhaseInc()
{
    // Convert zoomed display size to FFT bins
    auto freq = 0.5f - tuner.centre() / (freqZoomLevel * (float)fftSize);
    return freq * Tau;
}

std::vector<float> SpectrogramPlot::getTunerTaps()
{
    float cutoff = tuner.deviation() / (freqZoomLevel * (float)fftSize);
    float gain = pow(10.0f, powerMax / -10.0f);
    auto atten = 60.0f;
    auto len = estimate_req_filter_len(std::min(cutoff, 0.05f), atten);
    auto taps = std::vector<float>(len);
    liquid_firdes_kaiser(len, cutoff, atten, 0.0f, taps.data());
    std::transform(taps.begin(), taps.end(), taps.begin(),
                   std::bind(std::multiplies<float>(), std::placeholders::_1, gain));
    return taps;
}

int SpectrogramPlot::linesPerTile()
{
    return tileSize / fftSize;
}

bool SpectrogramPlot::mouseEvent(QEvent::Type type, QMouseEvent *event)
{
    if (annotationEditMode && sigmfAnnotationsEnabled) {
        const int handleMargin = 6;
        // Map plot-local mouse coordinates to the viewport frame the annotation
        // locations are stored in (x needs no offset, y does).
        int mx = event->pos().x();
        int my = event->pos().y() + annotationPixelOffsetY;

        if (annotationDragging) {
            if (type == QEvent::MouseMove) {
                int dx = mx - annotationDragStart.x();
                int dy = my - annotationDragStart.y();
                if (dx != 0 || dy != 0)
                    annotationDragMoved = true;

                AnnotationRegion r = annotationDragAnchor;
                const AnnotationRegion::Handle h = annotationDragHandle;
                const bool moveL = h == AnnotationRegion::Left || h == AnnotationRegion::TopLeft || h == AnnotationRegion::BottomLeft;
                const bool moveR = h == AnnotationRegion::Right || h == AnnotationRegion::TopRight || h == AnnotationRegion::BottomRight;
                const bool moveT = h == AnnotationRegion::Top || h == AnnotationRegion::TopLeft || h == AnnotationRegion::TopRight;
                const bool moveB = h == AnnotationRegion::Bottom || h == AnnotationRegion::BottomLeft || h == AnnotationRegion::BottomRight;

                const int xMin = 0, xMax = annotationRectWidth;
                const int yMin = annotationPixelOffsetY, yMax = annotationPixelOffsetY + annotationRectHeight;

                if (h == AnnotationRegion::Body) {
                    dx = clamp(dx, xMin - annotationDragAnchor.left, xMax - annotationDragAnchor.right);
                    dy = clamp(dy, yMin - annotationDragAnchor.top, yMax - annotationDragAnchor.bottom);
                    r.left += dx; r.right += dx; r.top += dy; r.bottom += dy;
                } else {
                    if (moveL) r.left = clamp(annotationDragAnchor.left + dx, xMin, xMax);
                    if (moveR) r.right = clamp(annotationDragAnchor.right + dx, xMin, xMax);
                    if (moveT) r.top = clamp(annotationDragAnchor.top + dy, yMin, yMax);
                    if (moveB) r.bottom = clamp(annotationDragAnchor.bottom + dy, yMin, yMax);
                }

                commitAnnotationDrag(r);
                emit repaint();
                return true;
            } else if (type == QEvent::MouseButtonRelease && event->button() == Qt::LeftButton) {
                annotationDragging = false;
                if (annotationDragMoved) {
                    inputSource->annotationsDirty = true;
                    emit annotationsChanged();
                }
                return true;
            }
            return true;
        }

        if (annotationCreating) {
            if (type == QEvent::MouseMove) {
                int cx = clamp(mx, 0, annotationRectWidth);
                int cy = clamp(my, annotationPixelOffsetY, annotationPixelOffsetY + annotationRectHeight);
                annotationCreateRegion.left = std::min(annotationCreateStart.x(), cx);
                annotationCreateRegion.right = std::max(annotationCreateStart.x(), cx);
                annotationCreateRegion.top = std::min(annotationCreateStart.y(), cy);
                annotationCreateRegion.bottom = std::max(annotationCreateStart.y(), cy);
                emit repaint();
                return true;
            } else if (type == QEvent::MouseButtonRelease && event->button() == Qt::LeftButton) {
                annotationCreating = false;
                if (annotationCreateRegion.right - annotationCreateRegion.left >= 3) {
                    createAnnotation();
                    commitAnnotationDrag(annotationCreateRegion);
                    inputSource->annotationsDirty = true;
                    emit annotationsChanged();
                }
                emit repaint();
                return true;
            }
            return true;
        }

        if (type == QEvent::MouseButtonPress && event->button() == Qt::LeftButton) {
            const bool alt = event->modifiers() & Qt::AltModifier;

            // A grabbed handle/edge/body of the current selection starts a drag;
            // Alt-click bypasses dragging to cycle the selection instead.
            AnnotationRegion region;
            if (!alt && selectedAnnotationRegion(region)) {
                AnnotationRegion::Handle h = region.handleAt(mx, my, handleMargin);
                if (h != AnnotationRegion::None) {
                    annotationDragging = true;
                    annotationDragMoved = false;
                    annotationDragHandle = h;
                    annotationDragAnchor = region;
                    annotationDragStart = QPoint(mx, my);
                    return true;
                }
            }

            if (selectAnnotationAtViewport(mx, my, alt)) {
                if (!alt && selectedAnnotationRegion(region)) {
                    AnnotationRegion::Handle h = region.handleAt(mx, my, handleMargin);
                    if (h != AnnotationRegion::None) {
                        annotationDragging = true;
                        annotationDragMoved = false;
                        annotationDragHandle = h;
                        annotationDragAnchor = region;
                        annotationDragStart = QPoint(mx, my);
                    }
                }
                return true;
            }

            clearAnnotationSelection();
            annotationCreating = true;
            annotationCreateStart = QPoint(mx, my);
            annotationCreateRegion.left = annotationCreateRegion.right = mx;
            annotationCreateRegion.top = annotationCreateRegion.bottom = my;
            return true;
        } else if (type == QEvent::MouseMove) {
            AnnotationRegion region;
            AnnotationRegion::Handle h = AnnotationRegion::None;
            if (selectedAnnotationRegion(region))
                h = region.handleAt(mx, my, handleMargin);
            updateAnnotationHoverCursor(h);
        }
    }

    if (tunerEnabled() && !annotationCursorOverriden)
        return tuner.mouseEvent(type, event);

    return false;
}

bool SpectrogramPlot::selectedAnnotationRegion(AnnotationRegion &region)
{
    if (selectedAnnotationIndex < 0)
        return false;
    for (auto &loc : visibleAnnotationLocations) {
        if ((int)loc.index == selectedAnnotationIndex) {
            region.left = loc.left();
            region.right = loc.right();
            region.top = loc.top();
            region.bottom = loc.bottom();
            return true;
        }
    }
    return false;
}

void SpectrogramPlot::updateAnnotationHoverCursor(AnnotationRegion::Handle handle)
{
    if (handle != AnnotationRegion::None) {
        Qt::CursorShape shape = AnnotationRegion::cursorShape(handle);
        if (!annotationCursorOverriden) {
            QApplication::setOverrideCursor(QCursor(shape));
            annotationCursorOverriden = true;
            annotationCursorShape = shape;
        } else if (annotationCursorShape != shape) {
            QApplication::restoreOverrideCursor();
            QApplication::setOverrideCursor(QCursor(shape));
            annotationCursorShape = shape;
        }
    } else if (annotationCursorOverriden) {
        QApplication::restoreOverrideCursor();
        annotationCursorOverriden = false;
    }
}

void SpectrogramPlot::commitAnnotationDrag(const AnnotationRegion &region)
{
    if (selectedAnnotationIndex < 0
        || selectedAnnotationIndex >= (int)inputSource->annotationList.size())
        return;
    if (inputSource->count() == 0 || annotationRectHeight == 0)
        return;

    Annotation &a = inputSource->annotationList[selectedAnnotationIndex];

    const int stride = getStride();
    const int left = std::min(region.left, region.right);
    const int right = std::max(region.left, region.right);
    const int top = std::min(region.top, region.bottom);
    const int bottom = std::max(region.top, region.bottom);

    // Pixels -> samples (inverse of paintAnnotations).
    const size_t maxSample = inputSource->count() - 1;
    long long s0 = (long long)annotationSampleRangeMin + (long long)left * stride;
    long long s1 = (long long)annotationSampleRangeMin + (long long)right * stride;
    s0 = clamp<long long>(s0, 0, (long long)maxSample);
    s1 = clamp<long long>(s1, 0, (long long)maxSample);
    a.sampleRange = { (size_t)s0, (size_t)std::max(s0, s1) };

    // Pixels -> RF Hz. Only write a frequency band if the box has vertical
    // extent; a purely horizontal edit keeps a time-only annotation time-only.
    const int zero = annotationPixelOffsetY + annotationRectHeight / 2;
    if (bottom - top >= 1) {
        double fTop = inputSource->getFrequency()
            + (double)(zero - top) / annotationRectHeight * sampleRate;
        double fBottom = inputSource->getFrequency()
            + (double)(zero - bottom) / annotationRectHeight * sampleRate;
        a.frequencyRange = { std::min(fTop, fBottom), std::max(fTop, fBottom) };
        a.hasFrequencyRange = true;
    }
}

int SpectrogramPlot::createAnnotation()
{
    Annotation a(range_t<size_t>{0, 0}, range_t<double>{0, 0}, "", "");
    a.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    a.extras = QJsonObject{ {"core:generator", QStringLiteral("inspectrum")} };
    a.hasFrequencyRange = false;
    inputSource->annotationList.push_back(a);
    selectedAnnotationIndex = (int)inputSource->annotationList.size() - 1;
    return selectedAnnotationIndex;
}

void SpectrogramPlot::leaveEvent()
{
    if (annotationCursorOverriden) {
        QApplication::restoreOverrideCursor();
        annotationCursorOverriden = false;
    }
    if (tunerEnabled())
        tuner.leaveEvent();
}

std::shared_ptr<AbstractSampleSource> SpectrogramPlot::output()
{
    return tunerTransform;
}

void SpectrogramPlot::setFFTSize(int size)
{
    float sizeScale = float(size) / float(fftSize);
    fftSize = size;
    fft.reset(new FFT(fftSize));

    window.reset(new float[fftSize]);
    for (int i = 0; i < fftSize; i++) {
        window[i] = 0.5f * (1.0f - cos(Tau * i / (fftSize - 1)));
    }

    setHeight(spectrogramHeight() * freqZoomLevel);
    auto dev = tuner.deviation();
    auto centre = tuner.centre();
    tuner.setHeight(height());
    tuner.setDeviation( dev * sizeScale );
    tuner.setCentre( centre * sizeScale );
}

void SpectrogramPlot::setPowerMax(int power)
{
    powerMax = power;
    pixmapCache.clear();
    tunerMoved();
}

void SpectrogramPlot::setPowerMin(int power)
{
    powerMin = power;
    pixmapCache.clear();
}

void SpectrogramPlot::setZoomLevel(int zoom)
{
    zoomLevel = zoom;
}

int SpectrogramPlot::spectrogramHeight()
{
    // Number of FFT bins displayed vertically, before applying freqZoomLevel
    return inputSource->realSignal() ? fftSize / 2 : fftSize;
}

void SpectrogramPlot::setFrequencyZoomLevel(int zoom)
{
    // Rescale the tuner so it stays over the same frequency after zooming
    float scale = (float)zoom / (float)freqZoomLevel;
    auto dev = tuner.deviation();
    auto centre = tuner.centre();

    freqZoomLevel = zoom;
    setHeight(spectrogramHeight() * freqZoomLevel);

    tuner.setHeight(height());
    tuner.setDeviation(dev * scale);
    tuner.setCentre(centre * scale);

    emit repaint();
}

void SpectrogramPlot::setSampleRate(double rate)
{
    sampleRate = rate;
}

void SpectrogramPlot::enableScales(bool enabled)
{
   frequencyScaleEnabled = enabled;
}

void SpectrogramPlot::enableAnnotations(bool enabled)
{
   sigmfAnnotationsEnabled = enabled;
}

bool SpectrogramPlot::isAnnotationsEnabled(void)
{
    return sigmfAnnotationsEnabled;
}

void SpectrogramPlot::setAnnotationEditMode(bool enabled)
{
    annotationEditMode = enabled;
    if (!enabled)
        selectedAnnotationIndex = -1;
    emit repaint();
}

bool SpectrogramPlot::isAnnotationEditMode(void)
{
    return annotationEditMode;
}

bool SpectrogramPlot::hasSelectedAnnotation(void)
{
    return selectedAnnotationIndex >= 0
        && selectedAnnotationIndex < (int)inputSource->annotationList.size();
}

bool SpectrogramPlot::deleteSelectedAnnotation(void)
{
    if (!hasSelectedAnnotation())
        return false;

    auto &list = inputSource->annotationList;
    list.erase(list.begin() + selectedAnnotationIndex);
    selectedAnnotationIndex = -1;
    inputSource->annotationsDirty = true;
    emit repaint();
    return true;
}

void SpectrogramPlot::clearAnnotationSelection(void)
{
    if (selectedAnnotationIndex != -1) {
        selectedAnnotationIndex = -1;
        emit repaint();
    }
}

bool SpectrogramPlot::selectedAnnotationCopy(Annotation &out)
{
    if (selectedAnnotationIndex < 0
        || selectedAnnotationIndex >= (int)inputSource->annotationList.size())
        return false;
    out = inputSource->annotationList[selectedAnnotationIndex];
    return true;
}

void SpectrogramPlot::updateSelectedAnnotation(const Annotation &edited)
{
    if (selectedAnnotationIndex < 0
        || selectedAnnotationIndex >= (int)inputSource->annotationList.size())
        return;
    // The caller passes a copy of the current annotation with edited fields, so
    // uuid and extras (generator + extension keys) are carried through intact.
    inputSource->annotationList[selectedAnnotationIndex] = edited;
    inputSource->annotationsDirty = true;
    emit annotationsChanged();
    emit repaint();
}

bool SpectrogramPlot::selectAnnotationAtViewport(int x, int y, bool cycle)
{
    std::vector<const AnnotationLocation *> hits;
    for (auto &loc : visibleAnnotationLocations)
        if (loc.isInside(x, y))
            hits.push_back(&loc);

    if (hits.empty())
        return false;

    std::sort(hits.begin(), hits.end(),
        [](const AnnotationLocation *a, const AnnotationLocation *b) {
            return a->area() < b->area();
        });

    size_t chosen = hits.front()->index;
    if (cycle) {
        for (size_t k = 0; k < hits.size(); k++) {
            if ((int)hits[k]->index == selectedAnnotationIndex) {
                chosen = hits[(k + 1) % hits.size()]->index;
                break;
            }
        }
    }
    selectedAnnotationIndex = (int)chosen;
    emit repaint();
    return true;
}

bool SpectrogramPlot::tunerEnabled()
{
    return (tunerTransform->subscriberCount() > 0);
}

void SpectrogramPlot::tunerMoved()
{
    tunerTransform->setFrequency(getTunerPhaseInc());
    tunerTransform->setTaps(getTunerTaps());
    tunerTransform->setRelativeBandwith(tuner.deviation() * 2.0 / height());

    // TODO: for invalidating traceplot cache, this shouldn't really go here
    QPixmapCache::clear();

    emit repaint();
}

uint qHash(const TileCacheKey &key, uint seed)
{
    return key.fftSize ^ key.zoomLevel ^ key.sample ^ seed;
}
