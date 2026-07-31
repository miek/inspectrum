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

#include <QMessageBox>
#include <QtWidgets>
#include <QPixmapCache>
#include <QRubberBand>
#include <sstream>

#include "mainwindow.h"
#include "util.h"

MainWindow::MainWindow()
{
    setWindowTitle(tr("inspectrum"));

    QPixmapCache::setCacheLimit(40960);

    dock = new SpectrogramControls(tr("Controls"), this);
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    addDockWidget(Qt::LeftDockWidgetArea, dock);

    input = new InputSource();
    input->subscribe(this);

    plots = new PlotView(input);
    setCentralWidget(plots);

    burstDock = new BurstDock(tr("Bursts"), this);
    burstDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    burstDock->setInput(input);
    addDockWidget(Qt::RightDockWidgetArea, burstDock);
    burstDock->hide();

    QMenu *fileMenu = menuBar()->addMenu(tr("&File"));
    QAction *openAction = fileMenu->addAction(tr("&Open..."));
    openAction->setShortcut(QKeySequence::Open);
    connect(openAction, &QAction::triggered, dock, &SpectrogramControls::fileOpenButtonClicked);
    QAction *saveSigMFAction = fileMenu->addAction(tr("&Save SigMF metadata..."));
    saveSigMFAction->setShortcut(QKeySequence::Save);
    connect(saveSigMFAction, &QAction::triggered, this, &MainWindow::saveSigMFMetaData);

    QFont statusFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    statusBar()->setFont(statusFont);
 
    // Connect dock inputs
    connect(dock, &SpectrogramControls::openFile, this, &MainWindow::openFile);
    connect(dock->sampleRate, static_cast<void (QLineEdit::*)(const QString&)>(&QLineEdit::textChanged), this, static_cast<void (MainWindow::*)(QString)>(&MainWindow::setSampleRate));
    connect(dock->centerFrequency, static_cast<void (QLineEdit::*)(const QString&)>(&QLineEdit::textChanged), this, static_cast<void (MainWindow::*)(QString)>(&MainWindow::setCenterFrequency));
    connect(dock, static_cast<void (SpectrogramControls::*)(int, int)>(&SpectrogramControls::fftOrZoomChanged), plots, &PlotView::setFFTAndZoom);
    connect(dock->freqZoomLevelSlider, &QSlider::valueChanged, plots, &PlotView::setFrequencyZoom);
    connect(dock->powerMaxSlider, &QSlider::valueChanged, plots, &PlotView::setPowerMax);
    connect(dock->powerMinSlider, &QSlider::valueChanged, plots, &PlotView::setPowerMin);
    connect(dock->cursorsCheckBox, &QCheckBox::stateChanged, plots, &PlotView::enableCursors);
    connect(dock->scalesCheckBox, &QCheckBox::stateChanged, plots, &PlotView::enableScales);
    connect(dock->annosCheckBox, &QCheckBox::stateChanged, plots, &PlotView::enableAnnotations);
    connect(dock->annosCheckBox, &QCheckBox::stateChanged, dock, &SpectrogramControls::enableAnnotations);
    connect(dock->annoEditCheckBox, &QCheckBox::stateChanged, plots, &PlotView::enableAnnotationEditMode);
    connect(dock->commentsCheckBox, &QCheckBox::stateChanged, plots, &PlotView::enableAnnotationCommentsTooltips);
    connect(dock->cursorSymbolsSpinBox, static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged), plots, &PlotView::setCursorSegments);

    // Connect dock outputs
    connect(plots, &PlotView::timeSelectionChanged, dock, &SpectrogramControls::timeSelectionChanged);
    connect(plots, &PlotView::zoomIn, dock, &SpectrogramControls::zoomIn);
    connect(plots, &PlotView::zoomOut, dock, &SpectrogramControls::zoomOut);
    connect(plots, &PlotView::setSymbolCount, dock->cursorSymbolsSpinBox, [spinBox = dock->cursorSymbolsSpinBox](int symbols) {
        QSignalBlocker blocker(spinBox);
        spinBox->setValue(symbols);
    });
    connect(burstDock, &BurstDock::burstSelected, this, [this](size_t start, size_t end) {
        // Enabling cursors resets the selection, so do it before selecting the burst
        if (!dock->cursorsCheckBox->isChecked())
            dock->cursorsCheckBox->setChecked(true);
        plots->selectSamples(start, end);
    });
    connect(burstDock, &BurstDock::annotationsCreated, this, [this]() {
        unsavedAnnotations = true;
        updateWindowTitle();
        plots->repaint();
    });
    connect(plots, &PlotView::detectBurstsRequested, this, [this]() {
        burstDock->show();
        burstDock->raise();
    });
    connect(plots, &PlotView::annotationsChanged, this, [this]() {
        unsavedAnnotations = true;
        updateWindowTitle();
    });
    connect(plots, &PlotView::statusMessage, this, [this](const QString &message) {
        if (message.isEmpty())
            statusBar()->clearMessage();
        else
            statusBar()->showMessage(message);
    });

    // Set defaults after making connections so everything is in sync
    dock->setDefaults();

    QSettings settings;
    auto geometry = settings.value("MainWindowGeometry").toByteArray();
    if (geometry.isEmpty() || !restoreGeometry(geometry)) {
        resize(1024, 768);
    }
}

void MainWindow::openFile(QString fileName)
{
    currentFileName = fileName.section('/', -1, -1);
    unsavedAnnotations = false;
    updateWindowTitle();

    burstDock->clearBursts();

    QFileInfo fileInfo(fileName);
    QString basename = fileInfo.fileName();
    QString suffix = fileInfo.suffix().toLower();

    // Try to parse osmocom_fft filenames and extract the sample rate and center frequency.
    // Example file name: "name-f2.411200e+09-s5.000000e+06-t20160807180210.cfile"
    QRegularExpression rx(QRegularExpression::anchoredPattern("(.*)-f(.*)-s(.*)-.*\\.cfile"));

    auto match = rx.match(basename);
    if (match.hasMatch()) {
        QString centerfreq = match.captured(2);
        QString samplerate = match.captured(3);

        std::stringstream ss(samplerate.toUtf8().constData());

        // Needs to be a double as the number is in scientific format
        double rate;
        ss >> rate;
        if (!ss.fail()) {
            setSampleRate(rate);
        }

        ss.clear();
        ss.str(centerfreq.toUtf8().constData());

        double center;
        ss >> center;
        if (!ss.fail()) {
            setCenterFrequency(center);
        }
    } else {
        // Try to parse filenames of the form NAME_CENTERFREQ_SAMPLERATE.ext,
        // with an optional trailing non-numeric tag such as gqrx's "_fc".
        QRegularExpression underscoreRx(QRegularExpression::anchoredPattern(
            "(.+)_([0-9]+(?:\\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)_([0-9]+(?:\\.[0-9]+)?(?:[eE][+-]?[0-9]+)?)(?:_[^0-9.]+)?\\.[^.]+"
        ));

        auto underscoreMatch = underscoreRx.match(basename);
        if (underscoreMatch.hasMatch()) {
            bool centerOk = false;
            bool rateOk = false;
            double center = underscoreMatch.captured(2).toDouble(&centerOk);
            double rate = underscoreMatch.captured(3).toDouble(&rateOk);

            if (centerOk)
                setCenterFrequency(center);
            if (rateOk)
                setSampleRate(rate);
        }
    }

    try
    {
        input->openFile(fileName.toUtf8().constData());
    }
    catch (const std::exception &ex)
    {
        QMessageBox msgBox(QMessageBox::Critical, "Inspectrum openFile error", QString("%1: %2").arg(fileName).arg(ex.what()));
        msgBox.exec();
    }
}

void MainWindow::invalidateEvent()
{
    plots->setSampleRate(input->rate());

    // Only update the text box if it is not already representing
    // the current value. Otherwise the cursor might jump or the
    // representation might change (e.g. to scientific).
    double currentValue = dock->sampleRate->text().toDouble();
    if(QString::number(input->rate()) != QString::number(currentValue)) {
        setSampleRate(input->rate());
    }

    double currentFrequency = dock->centerFrequency->text().toDouble();
    if(QString::number(input->getFrequency()) != QString::number(currentFrequency)) {
        setCenterFrequency(input->getFrequency());
    }
}

void MainWindow::setSampleRate(QString rate)
{
    auto sampleRate = rate.toDouble();
    input->setSampleRate(sampleRate);
    plots->setSampleRate(sampleRate);

    // Save the sample rate in settings as we're likely to be opening the same file across multiple runs
    QSettings settings;
    settings.setValue("SampleRate", sampleRate);
}

void MainWindow::setSampleRate(double rate)
{
    dock->sampleRate->setText(QString::number(rate));
}

void MainWindow::setCenterFrequency(QString frequency)
{
    auto centerFrequency = frequency.toDouble();
    input->setFrequency(centerFrequency);
    plots->setCenterFrequency(centerFrequency);
}

void MainWindow::setCenterFrequency(double frequency)
{
    dock->centerFrequency->setText(QString::number(frequency));
}

void MainWindow::setFormat(QString fmt)
{
    input->setFormat(fmt.toUtf8().constData());
}

void MainWindow::saveSigMFMetaData()
{
    if (!input->canSaveMetaData()) {
        QMessageBox::information(this, tr("Save SigMF metadata"),
            tr("Open a file first."));
        return;
    }

    QString path = QFileDialog::getSaveFileName(this, tr("Save SigMF metadata"),
        input->suggestedMetaFilename(), tr("SigMF metadata (*.sigmf-meta)"));
    if (path.isEmpty())
        return;

    try {
        input->saveMetaData(path);
        unsavedAnnotations = false;
        updateWindowTitle();
        statusBar()->showMessage(tr("Saved SigMF metadata to %1").arg(path), 5000);
    }
    catch (const std::exception &ex) {
        QMessageBox::critical(this, tr("Save SigMF metadata"),
            QString("%1: %2").arg(path).arg(ex.what()));
    }
}

void MainWindow::updateWindowTitle()
{
    QString title = QApplication::applicationName();
    if (!currentFileName.isEmpty())
        title += ": " + currentFileName;
    if (unsavedAnnotations)
        title += " *";
    setWindowTitle(title);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    QSettings settings;
    settings.setValue("MainWindowGeometry", saveGeometry());
    QMainWindow::closeEvent(event);
}
