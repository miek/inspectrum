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

#include <QFormLayout>
#include <QHeaderView>
#include <QProgressDialog>
#include <QVBoxLayout>

static QString formatTime(double seconds)
{
    double abs = std::abs(seconds);
    if (abs < 1e-3)
        return QString::asprintf("%.3f µs", seconds * 1e6);
    if (abs < 1.0)
        return QString::asprintf("%.3f ms", seconds * 1e3);
    return QString::asprintf("%.6f s", seconds);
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
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(table);

    summaryLabel = new QLabel(widget);
    summaryLabel->setWordWrap(true);
    layout->addWidget(summaryLabel);

    widget->setLayout(layout);
    setWidget(widget);

    connect(detectButton, &QPushButton::clicked, this, &BurstDock::detect);
    connect(table, &QTableWidget::currentCellChanged, this,
            [this](int row, int, int, int) { currentRowChanged(row); });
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
    summaryLabel->clear();
}

void BurstDock::detect()
{
    if (input == nullptr || input->count() == 0) {
        summaryLabel->setText(tr("No file loaded"));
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

    summaryLabel->setText(tr("%1 burst(s) found, noise floor %2 dBFS")
                              .arg(bursts.size())
                              .arg(result.noiseFloorDb, 0, 'f', 1));
}

void BurstDock::currentRowChanged(int row)
{
    if (populating || row < 0 || row >= (int)bursts.size())
        return;
    emit burstSelected(bursts[row].start, bursts[row].end);
}
