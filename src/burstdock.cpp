/*
 *  Copyright (C) 2026, Nicolas Guillaume <nicol@sguillau.me>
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

#include "burstdock.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include <QFormLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QMessageBox>
#include <QProgressDialog>
#include <QUuid>
#include <QVBoxLayout>

#include "fft.h"

static QString formatTime(double seconds)
{
    double abs = std::abs(seconds);
    if (abs < 1e-3)
        return QString::asprintf("%.3f µs", seconds * 1e6);
    if (abs < 1.0)
        return QString::asprintf("%.3f ms", seconds * 1e3);
    return QString::asprintf("%.6f s", seconds);
}

static bool estimateBurstBand(InputSource *input, const Burst &burst,
                              double sampleRate, double centerFreq,
                              double thresholdDb, double &lower, double &upper)
{
    const size_t len = (burst.end > burst.start) ? (burst.end - burst.start) : 0;
    if (len < 64 || sampleRate <= 0.0)
        return false;

    int N = 4096;
    while ((size_t)N > len)
        N /= 2;
    if (N < 64)
        return false;

    std::vector<float> win(N);
    for (int i = 0; i < N; i++)
        win[i] = 0.5f * (1.0f - std::cos(2.0 * M_PI * i / (N - 1)));

    FFT fft(N);
    std::vector<double> power(N, 0.0);
    std::vector<std::complex<float>> buf(N);
    const size_t hop = N / 2;
    size_t windows = 0;
    for (size_t pos = burst.start; pos + (size_t)N <= burst.end; pos += hop) {
        auto samples = input->getSamples(pos, N);
        if (samples == nullptr)
            break;
        for (int i = 0; i < N; i++)
            buf[i] = samples[i] * win[i];
        fft.process(buf.data(), buf.data());
        for (int i = 0; i < N; i++)
            power[i] += (double)std::norm(buf[i]);
        windows++;
    }
    if (windows == 0)
        return false;
    for (int i = 0; i < N; i++)
        power[i] /= windows;

    std::vector<double> sorted(power);
    std::nth_element(sorted.begin(), sorted.begin() + N / 2, sorted.end());
    const double noiseFloor = std::max(sorted[N / 2], 1e-30);
    const double thr = noiseFloor * std::pow(10.0, thresholdDb / 10.0);

    const double binWidth = sampleRate / N;
    double minOff = 0.0, maxOff = 0.0;
    bool any = false;
    for (int b = 0; b < N; b++) {
        if (power[b] <= thr)
            continue;
        // FFTW output order: bins [0, N/2) are positive, [N/2, N) are negative.
        const double off = ((b < N / 2) ? b : b - N) * binWidth;
        if (!any) {
            minOff = maxOff = off;
            any = true;
        } else {
            minOff = std::min(minOff, off);
            maxOff = std::max(maxOff, off);
        }
    }
    if (!any)
        return false;

    lower = std::max(centerFreq + minOff - binWidth * 0.5, centerFreq - sampleRate / 2.0);
    upper = std::min(centerFreq + maxOff + binWidth * 0.5, centerFreq + sampleRate / 2.0);
    return upper > lower;
}

BurstDock::BurstDock(const QString &title, QWidget *parent)
    : QDockWidget::QDockWidget(title, parent)
{
    auto widget = new QWidget(this);
    auto layout = new QVBoxLayout(widget);

    auto form = new QFormLayout();

    thresholdSpin = new QDoubleSpinBox(widget);
    thresholdSpin->setRange(1.0, 60.0);
    thresholdSpin->setValue(8.0);
    thresholdSpin->setDecimals(1);
    thresholdSpin->setSuffix(" dB");
    form->addRow(new QLabel(tr("Threshold:")), thresholdSpin);

    minLengthSpin = new QDoubleSpinBox(widget);
    minLengthSpin->setRange(0.001, 10000.0);
    minLengthSpin->setValue(0.1);
    minLengthSpin->setDecimals(3);
    minLengthSpin->setSuffix(" ms");
    form->addRow(new QLabel(tr("Min. length:")), minLengthSpin);

    mergeGapSpin = new QDoubleSpinBox(widget);
    mergeGapSpin->setRange(0.0, 10000.0);
    mergeGapSpin->setValue(0.3);
    mergeGapSpin->setDecimals(3);
    mergeGapSpin->setSuffix(" ms");
    form->addRow(new QLabel(tr("Merge gap:")), mergeGapSpin);

    layout->addLayout(form);

    detectButton = new QPushButton(tr("Detect bursts"), widget);
    layout->addWidget(detectButton);

    table = new QTableWidget(0, 4, widget);
    table->setHorizontalHeaderLabels({tr("#"), tr("Start"), tr("Length"), tr("Peak")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    layout->addWidget(table);

    createButton = new QPushButton(tr("Create annotations"), widget);
    createButton->setEnabled(false);
    layout->addWidget(createButton);

    widget->setLayout(layout);
    setWidget(widget);

    connect(detectButton, &QPushButton::clicked, this, &BurstDock::detect);
    connect(createButton, &QPushButton::clicked, this, &BurstDock::createAnnotations);
    connect(table, &QTableWidget::currentCellChanged, this,
            [this](int row, int, int, int) { currentRowChanged(row); });
    connect(table, &QTableWidget::itemSelectionChanged, this, [this]() {
        createButton->setEnabled(!table->selectionModel()->selectedRows().isEmpty());
    });
}

void BurstDock::setInput(InputSource *input)
{
    this->input = input;
}

void BurstDock::clearBursts()
{
    bursts.clear();
    populating = true;
    table->setRowCount(0);
    populating = false;
    createButton->setEnabled(false);
}

void BurstDock::detect()
{
    if (input == nullptr || input->count() == 0) {
        QMessageBox::information(this, tr("Detect bursts"), tr("No file loaded"));
        return;
    }

    double sampleRate = input->rate();

    BurstDetector::Params params;
    params.thresholdDb = thresholdSpin->value();
    params.minLengthMs = minLengthSpin->value();
    params.mergeGapMs = mergeGapSpin->value();

    QProgressDialog progress(tr("Detecting bursts..."), tr("Cancel"), 0, 1000, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);

    auto result = BurstDetector::detect(
        *input, sampleRate, params,
        [&progress](size_t done, size_t total) {
            progress.setValue((int)(done * 1000 / total));
            return !progress.wasCanceled();
        });
    progress.close();

    if (result.cancelled)
        return;

    bursts = result.bursts;

    populating = true;
    table->setRowCount((int)bursts.size());
    for (int row = 0; row < (int)bursts.size(); row++) {
        const auto &burst = bursts[row];
        double start = burst.start / sampleRate;
        double length = (burst.end - burst.start) / sampleRate;
        table->setItem(row, 0, new QTableWidgetItem(QString::number(row + 1)));
        table->setItem(row, 1, new QTableWidgetItem(formatTime(start)));
        table->setItem(row, 2, new QTableWidgetItem(formatTime(length)));
        table->setItem(row, 3, new QTableWidgetItem(QString::asprintf("%.1f dB", burst.peakPowerDb)));
    }
    table->setCurrentCell(-1, -1);
    populating = false;
    createButton->setEnabled(false);
}

void BurstDock::currentRowChanged(int row)
{
    if (populating || row < 0 || row >= (int)bursts.size())
        return;
    emit burstSelected(bursts[row].start, bursts[row].end);
}

void BurstDock::createAnnotations()
{
    if (input == nullptr || bursts.empty())
        return;

    auto selectedRows = table->selectionModel()->selectedRows();
    if (selectedRows.isEmpty())
        return;

    std::vector<int> rows;
    for (const auto &index : selectedRows)
        rows.push_back(index.row());
    std::sort(rows.begin(), rows.end());

    const double sampleRate = input->rate();
    const double centerFreq = input->getFrequency();
    const double thresholdDb = thresholdSpin->value();

    int created = 0;
    for (int row : rows) {
        if (row < 0 || row >= (int)bursts.size())
            continue;
        const Burst &burst = bursts[row];

        Annotation annotation(
            range_t<size_t>{burst.start, (burst.end > burst.start) ? burst.end - 1 : burst.start},
            range_t<double>{0.0, 0.0},
            QString("Burst %1").arg(row + 1), "");
        annotation.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        annotation.extras = QJsonObject{ {"core:generator", QStringLiteral("inspectrum")} };
        annotation.hasSampleCount = true;

        double lower, upper;
        if (estimateBurstBand(input, burst, sampleRate, centerFreq, thresholdDb, lower, upper)) {
            annotation.frequencyRange = { lower, upper };
            annotation.hasFrequencyRange = true;
        } else {
            annotation.hasFrequencyRange = false;
        }

        input->annotationList.push_back(annotation);
        created++;
    }

    if (created > 0) {
        input->annotationsDirty = true;
        emit annotationsCreated();
    }
}
