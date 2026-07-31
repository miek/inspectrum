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

#pragma once

#include <QCache>
#include <QString>
#include <QWidget>
#include "fft.h"
#include "inputsource.h"
#include "plot.h"
#include "tuner.h"
#include "tunertransform.h"

#include <memory>
#include <array>
#include <math.h>
#include <cstdlib>
#include <vector>

class AnnotationLocation;


class TileCacheKey
{

public:
    TileCacheKey(int fftSize, int zoomLevel, size_t sample) {
        this->fftSize = fftSize;
        this->zoomLevel = zoomLevel;
        this->sample = sample;
    }

    bool operator==(const TileCacheKey &k2) const {
        return (this->fftSize == k2.fftSize) &&
               (this->zoomLevel == k2.zoomLevel) &&
               (this->sample == k2.sample);
    }

    int fftSize;
    int zoomLevel;
    size_t sample;
};

// A rectangular annotation edit region in viewport pixels. It reuses the
// Cursor press/move/release drag model (see cursor.cpp) but, unlike Cursor,
// its hit-testing is bounded to the box so the 4 edges and 4 corners each pick
// up their own drag. The 8 handles map to sample_start/count (left/right) and
// freq_upper/lower (top/bottom).
class AnnotationRegion
{
public:
    enum Handle {
        None, Body,
        Left, Right, Top, Bottom,
        TopLeft, TopRight, BottomLeft, BottomRight
    };

    int left = 0, right = 0, top = 0, bottom = 0;

    // Which handle (if any) sits under the given viewport point.
    Handle handleAt(int px, int py, int margin) const {
        const bool nearL = std::abs(px - left) <= margin;
        const bool nearR = std::abs(px - right) <= margin;
        const bool nearT = std::abs(py - top) <= margin;
        const bool nearB = std::abs(py - bottom) <= margin;
        const bool inX = px >= left - margin && px <= right + margin;
        const bool inY = py >= top - margin && py <= bottom + margin;

        if (nearL && nearT) return TopLeft;
        if (nearR && nearT) return TopRight;
        if (nearL && nearB) return BottomLeft;
        if (nearR && nearB) return BottomRight;
        if (nearL && inY) return Left;
        if (nearR && inY) return Right;
        if (nearT && inX) return Top;
        if (nearB && inX) return Bottom;
        if (inX && inY) return Body;
        return None;
    }

    static Qt::CursorShape cursorShape(Handle h) {
        switch (h) {
            case Left: case Right:   return Qt::SizeHorCursor;
            case Top: case Bottom:   return Qt::SizeVerCursor;
            case TopLeft: case BottomRight: return Qt::SizeFDiagCursor;
            case TopRight: case BottomLeft: return Qt::SizeBDiagCursor;
            case Body:               return Qt::SizeAllCursor;
            default:                 return Qt::ArrowCursor;
        }
    }
};

class SpectrogramPlot : public Plot
{
    Q_OBJECT

public:
    SpectrogramPlot(std::shared_ptr<SampleSource<std::complex<float>>> src);
    void invalidateEvent() override;
    std::shared_ptr<AbstractSampleSource> output() override;
    void paintFront(QPainter &painter, QRect &rect, range_t<size_t> sampleRange) override;
    void paintMid(QPainter &painter, QRect &rect, range_t<size_t> sampleRange) override;
    bool mouseEvent(QEvent::Type type, QMouseEvent *event) override;
    void leaveEvent();
    std::shared_ptr<SampleSource<std::complex<float>>> input() { return inputSource; };
    void setSampleRate(double sampleRate);
    bool tunerEnabled();
    void enableScales(bool enabled);
    void enableAnnotations(bool enabled);
    bool isAnnotationsEnabled();
    void setAnnotationEditMode(bool enabled);
    bool isAnnotationEditMode();
    bool hasSelectedAnnotation();
    bool deleteSelectedAnnotation();
    void clearAnnotationSelection();
    bool selectAnnotationAtViewport(int x, int y, bool cycle);
    bool selectedAnnotationCopy(Annotation &out);
    void updateSelectedAnnotation(const Annotation &edited);
    QString *mouseAnnotationComment(const QMouseEvent *event);

    bool getMouseFrequencyPower(int localY, size_t sample, double &frequency, float &power);

signals:
    void annotationsChanged();

public slots:
    void setFFTSize(int size);
    void setPowerMax(int power);
    void setPowerMin(int power);
    void setZoomLevel(int zoom);
    void setFrequencyZoomLevel(int zoom);
    void tunerMoved();

private:
    const int linesPerGraduation = 50;
    static const int tileSize = 65536; // This must be a multiple of the maximum FFT size

    std::shared_ptr<SampleSource<std::complex<float>>> inputSource;
    std::vector<AnnotationLocation> visibleAnnotationLocations;
    std::unique_ptr<FFT> fft;
    std::unique_ptr<float[]> window;
    QCache<TileCacheKey, QPixmap> pixmapCache;
    QCache<TileCacheKey, std::array<float, tileSize>> fftCache;
    uint colormap[256];

    int fftSize;
    int zoomLevel;
    int freqZoomLevel;
    float powerMax;
    float powerMin;
    double sampleRate;
    bool frequencyScaleEnabled;
    bool sigmfAnnotationsEnabled;
    bool annotationEditMode = false;
    int selectedAnnotationIndex = -1;
    int annotationPixelOffsetY = 0;   // rect.y()
    int annotationRectHeight = 0;
    int annotationRectWidth = 0;
    size_t annotationSampleRangeMin = 0;

    bool annotationDragging = false;
    AnnotationRegion::Handle annotationDragHandle = AnnotationRegion::None;
    AnnotationRegion annotationDragAnchor;   // region at drag start
    QPoint annotationDragStart;              // viewport pixel at drag start
    bool annotationDragMoved = false;
    bool annotationCursorOverriden = false;
    Qt::CursorShape annotationCursorShape = Qt::ArrowCursor;

    bool annotationCreating = false;
    QPoint annotationCreateStart;            // viewport pixel at press
    AnnotationRegion annotationCreateRegion; // live rubber-band, viewport pixels

    Tuner tuner;
    std::shared_ptr<TunerTransform> tunerTransform;

    QPixmap* getPixmapTile(size_t tile);
    float* getFFTTile(size_t tile);
    void getLine(float *dest, size_t sample);
    int getStride();
    int spectrogramHeight();
    float getTunerPhaseInc();
    std::vector<float> getTunerTaps();
    int linesPerTile();
    void paintFrequencyScale(QPainter &painter, QRect &rect);
    void paintAnnotations(QPainter &painter, QRect &rect, range_t<size_t> sampleRange);
    void paintAnnotationHandles(QPainter &painter, int x, int y, int width, int height);
    bool selectedAnnotationRegion(AnnotationRegion &region);
    void updateAnnotationHoverCursor(AnnotationRegion::Handle handle);
    void commitAnnotationDrag(const AnnotationRegion &region);
    int createAnnotation();
};

class AnnotationLocation
{
public:
    Annotation annotation;
    // Index of this annotation in inputSource->annotationList.
    size_t index;

    AnnotationLocation(Annotation annotation, size_t index, int x, int y, int width, int height)
        : annotation(annotation), index(index), x(x), y(y), width(width), height(height) {}

    bool isInside(int pos_x, int pos_y) {
        // Give a few pixels of tolerance so thin (e.g. time-only) boxes and
        // edges are still clickable.
        const int m = 3;
        return (x - m <= pos_x) && (pos_x <= x + width + m)
            && (y - m <= pos_y) && (pos_y <= y + height + m);
    }

    long area() const {
        return (long)width * (long)height;
    }

    int left() const { return x; }
    int top() const { return y; }
    int right() const { return x + width; }
    int bottom() const { return y + height; }

private:
    int x;
    int y;
    int width;
    int height;
};
