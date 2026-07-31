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

#pragma once

#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>

#include "burstdetector.h"
#include "inputsource.h"

class BurstDock : public QDockWidget
{
    Q_OBJECT

public:
    BurstDock(const QString &title, QWidget *parent);
    void setInput(InputSource *input);

signals:
    void burstSelected(size_t start, size_t end);
    void annotationsCreated();

public slots:
    void clearBursts();

private slots:
    void detect();
    void currentRowChanged(int row);
    void createAnnotations();

private:
    InputSource *input = nullptr;
    std::vector<Burst> bursts;
    bool populating = false;

    QDoubleSpinBox *thresholdSpin;
    QDoubleSpinBox *minLengthSpin;
    QDoubleSpinBox *mergeGapSpin;
    QPushButton *detectButton;
    QTableWidget *table;
    QPushButton *createButton;
};
