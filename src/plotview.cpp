/*
 *  Copyright (C) 2015-2016, Mike Walters <mike@flomp.net>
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

#include "plotview.h"
#include <cmath>
#include <iostream>
#include <fstream>
#include <QtGlobal>
#include <QApplication>
#include <QClipboard>
#include <QDebug>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QTimer>
#include <QtConcurrent>
#include <QGridLayout>
#include <QGroupBox>
#include <QCheckBox>
#include <QImage>
#include <QKeyEvent>
#include <QLineEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QRadioButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QToolTip>
#include <QVBoxLayout>
#include "plots.h"
#include "compute/autocorrelationcomputation.h"
#include "compute/bandwidthcomputation.h"
#include "compute/centerfrequencycomputation.h"
#include "compute/modulationcomputation.h"
#include "compute/powercomputation.h"
#include "compute/symbolratecomputation.h"

PlotView::PlotView(InputSource *input) : cursors(this), viewRange({0, 0})
{
    mainSampleSource = input;
    setDragMode(QGraphicsView::ScrollHandDrag);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setMouseTracking(true);
    enableCursors(false);
    connect(&cursors, &Cursors::cursorsMoved, this, &PlotView::cursorsMoved);

    spectrogramPlot = new SpectrogramPlot(std::shared_ptr<SampleSource<std::complex<float>>>(mainSampleSource));
    auto tunerOutput = std::dynamic_pointer_cast<SampleSource<std::complex<float>>>(spectrogramPlot->output());

    enableScales(true);

    enableAnnotations(true);
    enableAnnotationCommentsTooltips(true);

    addPlot(spectrogramPlot);

    connect(spectrogramPlot, &SpectrogramPlot::annotationsChanged, this, [this]() {
        emit annotationsChanged();
        viewport()->update();
    });

    mainSampleSource->subscribe(this);
}

void PlotView::addPlot(Plot *plot)
{
    plots.emplace_back(plot);
    connect(plot, &Plot::repaint, this, &PlotView::repaint);
}

void PlotView::mouseMoveEvent(QMouseEvent *event)
{
    updateAnnotationTooltip(event);
    updateStatusReadout(event);
    QGraphicsView::mouseMoveEvent(event);
}

static QString formatFrequency(double hz)
{
    double abs = std::abs(hz);
    if (abs >= 1e9)
        return QString::asprintf("%.6f GHz", hz / 1e9);
    if (abs >= 1e6)
        return QString::asprintf("%.6f MHz", hz / 1e6);
    if (abs >= 1e3)
        return QString::asprintf("%.3f kHz", hz / 1e3);
    return QString::asprintf("%.1f Hz", hz);
}

static QString formatTime(double seconds)
{
    double abs = std::abs(seconds);
    if (abs < 1e-6)
        return QString::asprintf("%.3f ns", seconds * 1e9);
    if (abs < 1e-3)
        return QString::asprintf("%.3f µs", seconds * 1e6);
    if (abs < 1.0)
        return QString::asprintf("%.3f ms", seconds * 1e3);
    return QString::asprintf("%.6f s", seconds);
}

void PlotView::updateStatusReadout(QMouseEvent *event)
{
    if (mainSampleSource == nullptr || mainSampleSource->count() == 0 || sampleRate == 0)
        return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    int mouseX = event->position().x();
    int mouseY = event->position().y();
#else
    int mouseX = event->pos().x();
    int mouseY = event->pos().y();
#endif

    int localY = mouseY + verticalScrollBar()->value();

    size_t sample = columnToSample(horizontalScrollBar()->value() + mouseX);
    double time = (double)sample / sampleRate;

    double frequency;
    float power;
    if (!spectrogramPlot->getMouseFrequencyPower(localY, sample, frequency, power)) {
        statusReadout.clear();
        updateStatusMessage();
        return;
    }

    QString powerText = std::isinf(power) ? QStringLiteral("—")
                                          : QString::asprintf("%.1f dBFS", power);

    statusReadout = QStringLiteral("Time: %1  Freq: %2  Power: %3")
                        .arg(formatTime(time), -13)
                        .arg(formatFrequency(frequency), -16)
                        .arg(powerText, -11);
    updateStatusMessage();
}

void PlotView::updateStatusMessage()
{
    QString message = statusReadout;
    if (!computeResult.isEmpty()) {
        if (!message.isEmpty())
            message += QStringLiteral("  ");
        message += computeResult;
    }
    emit statusMessage(message);
}

void PlotView::mouseReleaseEvent(QMouseEvent *event)
{
    // This is used to show the tooltip again on drag release if the mouse is
    // hovering over an annotation.
    updateAnnotationTooltip(event);
    QGraphicsView::mouseReleaseEvent(event);
}

void PlotView::keyPressEvent(QKeyEvent *event)
{
    if (spectrogramPlot != nullptr && spectrogramPlot->isAnnotationEditMode()
        && spectrogramPlot->hasSelectedAnnotation()) {
        if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
            if (spectrogramPlot->deleteSelectedAnnotation()) {
                emit annotationsChanged();
                viewport()->update();
                return;
            }
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            editAnnotationProperties();
            return;
        }
    }
    QGraphicsView::keyPressEvent(event);
}

void PlotView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (spectrogramPlot != nullptr && spectrogramPlot->isAnnotationEditMode()
        && spectrogramPlot->selectAnnotationAtViewport(event->pos().x(), event->pos().y(), false)) {
        viewport()->update();
        editAnnotationProperties();
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void PlotView::editAnnotationProperties()
{
    Annotation current;
    if (spectrogramPlot == nullptr || !spectrogramPlot->selectedAnnotationCopy(current))
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Edit annotation"));
    auto *form = new QFormLayout(&dialog);

    auto *labelEdit = new QLineEdit(current.label, &dialog);
    labelEdit->setMaxLength(255);
    form->addRow(tr("Label:"), labelEdit);

    auto *commentEdit = new QPlainTextEdit(current.comment, &dialog);
    commentEdit->setTabChangesFocus(true);
    form->addRow(tr("Comment:"), commentEdit);

    auto *startEdit = new QLineEdit(QString::number(current.sampleRange.minimum), &dialog);
    form->addRow(tr("Sample start:"), startEdit);

    auto *countEdit = new QLineEdit(
        QString::number(current.sampleRange.maximum - current.sampleRange.minimum + 1), &dialog);
    form->addRow(tr("Sample count:"), countEdit);

    auto *freqCheck = new QCheckBox(tr("Frequency bounds"), &dialog);
    freqCheck->setChecked(current.hasFrequencyRange);
    form->addRow(freqCheck);

    auto *lowerEdit = new QLineEdit(QString::number(current.frequencyRange.minimum, 'f', 1), &dialog);
    form->addRow(tr("Freq lower edge (Hz):"), lowerEdit);
    auto *upperEdit = new QLineEdit(QString::number(current.frequencyRange.maximum, 'f', 1), &dialog);
    form->addRow(tr("Freq upper edge (Hz):"), upperEdit);

    auto syncFreqEnabled = [=]() {
        lowerEdit->setEnabled(freqCheck->isChecked());
        upperEdit->setEnabled(freqCheck->isChecked());
    };
    syncFreqEnabled();
    connect(freqCheck, &QCheckBox::toggled, &dialog, syncFreqEnabled);

    auto *uuidEdit = new QLineEdit(current.uuid, &dialog);
    form->addRow(tr("UUID:"), uuidEdit);
    auto *generatorEdit = new QLineEdit(
        current.extras.value("core:generator").toString(), &dialog);
    form->addRow(tr("Generator:"), generatorEdit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;

    Annotation edited = current;   // keeps uuid/extras for the update path
    edited.label = labelEdit->text();
    edited.comment = commentEdit->toPlainText();

    bool okStart = false, okCount = false;
    qulonglong start = startEdit->text().toULongLong(&okStart);
    qulonglong count = countEdit->text().toULongLong(&okCount);
    if (okStart && okCount && count > 0) {
        edited.sampleRange = { (size_t)start, (size_t)(start + count - 1) };
        edited.hasSampleCount = true;
    }

    edited.hasFrequencyRange = freqCheck->isChecked();
    if (edited.hasFrequencyRange) {
        double lower = lowerEdit->text().toDouble();
        double upper = upperEdit->text().toDouble();
        edited.frequencyRange = { std::min(lower, upper), std::max(lower, upper) };
    }

    edited.uuid = uuidEdit->text();
    QString generator = generatorEdit->text();
    if (generator.isEmpty())
        edited.extras.remove("core:generator");
    else
        edited.extras["core:generator"] = generator;

    spectrogramPlot->updateSelectedAnnotation(edited);
    emit annotationsChanged();
    viewport()->update();
}

void PlotView::updateAnnotationTooltip(QMouseEvent *event)
{
    // If there are any mouse buttons pressed, we assume
    // that the plot is being dragged and hide the tooltip.
    bool isDrag = event->buttons() != Qt::NoButton;
    if (!annotationCommentsEnabled
        || !spectrogramPlot->isAnnotationsEnabled()
        || isDrag)  {
        QToolTip::hideText();
    } else {
        QString* comment = spectrogramPlot->mouseAnnotationComment(event);
        if (comment != nullptr) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            QToolTip::showText(event->globalPosition().toPoint(), *comment);
#else
            QToolTip::showText(event->globalPos(), *comment);
#endif
        } else {
            QToolTip::hideText();
        }
    }
}

void PlotView::contextMenuEvent(QContextMenuEvent * event)
{
    QMenu menu;

    // Get selected plot
    Plot *selectedPlot = nullptr;
    auto it = plots.begin();
    int y = -verticalScrollBar()->value();
    for (; it != plots.end(); it++) {
        auto&& plot = *it;
        if (range_t<int>{y, y + plot->height()}.contains(event->pos().y())) {
            selectedPlot = plot.get();
            break;
        }
        y += plot->height();
    }
    if (selectedPlot == nullptr)
        return;

    // In annotation edit mode, right-clicking selects the annotation under the
    // cursor and offers to delete it.
    if (selectedPlot == spectrogramPlot && spectrogramPlot->isAnnotationEditMode()) {
        spectrogramPlot->selectAnnotationAtViewport(event->pos().x(), event->pos().y(), false);
        viewport()->update();

        auto editAnnotation = new QAction("Edit annotation...", &menu);
        connect(
            editAnnotation, &QAction::triggered,
            this, [=]() {
                editAnnotationProperties();
            }
        );
        editAnnotation->setEnabled(spectrogramPlot->hasSelectedAnnotation());
        menu.addAction(editAnnotation);

        auto deleteAnnotation = new QAction("Delete annotation", &menu);
        connect(
            deleteAnnotation, &QAction::triggered,
            this, [=]() {
                if (spectrogramPlot->deleteSelectedAnnotation()) {
                    emit annotationsChanged();
                    updateView(false);
                }
            }
        );
        deleteAnnotation->setEnabled(spectrogramPlot->hasSelectedAnnotation());
        menu.addAction(deleteAnnotation);
        menu.addSeparator();
    }

    // Add actions to add derived plots
    // that are compatible with selectedPlot's output
    QMenu *plotsMenu = menu.addMenu("Add derived plot");
    auto src = selectedPlot->output();
    auto compatiblePlots = as_range(Plots::plots.equal_range(src->sampleType()));
    for (auto p : compatiblePlots) {
        auto plotInfo = p.second;
        auto action = new QAction(QString("Add %1").arg(plotInfo.name), plotsMenu);
        auto plotCreator = plotInfo.creator;
        connect(
            action, &QAction::triggered,
            this, [=]() {
                addPlot(plotCreator(src));
            }
        );
        plotsMenu->addAction(action);
    }

    // Add submenu for extracting symbols
    QMenu *extractMenu = menu.addMenu("Extract symbols");
    // Add action to extract symbols from selected plot to stdout
    auto extract = new QAction("To stdout", extractMenu);
    connect(
        extract, &QAction::triggered,
        this, [=]() {
            extractSymbols(src, false);
        }
    );
    extract->setEnabled(cursorsEnabled && (src->sampleType() == typeid(float)));
    extractMenu->addAction(extract);

    // Add action to extract symbols from selected plot to clipboard
    auto extractClipboard = new QAction("Copy to clipboard", extractMenu);
    connect(
        extractClipboard, &QAction::triggered,
        this, [=]() {
            extractSymbols(src, true);
        }
    );
    extractClipboard->setEnabled(cursorsEnabled && (src->sampleType() == typeid(float)));
    extractMenu->addAction(extractClipboard);

    // Add submenu for computations on the cursor selection
    auto computeSrc = src;
    if (selectedPlot == spectrogramPlot && !spectrogramPlot->tunerEnabled())
        computeSrc = spectrogramPlot->input();
    QMenu *computeMenu = menu.addMenu("Compute");
    bool haveSelection = cursorsEnabled && (selectedSamples.length() > 0);
    std::vector<std::shared_ptr<Computation>> computations = {
        std::make_shared<SymbolRateComputation>(computeSrc, selectedSamples, mainSampleSource->rate()),
        std::make_shared<CenterFrequencyComputation>(computeSrc, selectedSamples, mainSampleSource->rate()),
        std::make_shared<PowerComputation>(computeSrc, selectedSamples, mainSampleSource->rate()),
        std::make_shared<AutocorrelationComputation>(computeSrc, selectedSamples, mainSampleSource->rate()),
        std::make_shared<BandwidthComputation>(computeSrc, selectedSamples, mainSampleSource->rate()),
        std::make_shared<ModulationComputation>(computeSrc, selectedSamples, mainSampleSource->rate()),
    };
    for (auto computation : computations) {
        auto action = new QAction(computation->name(), computeMenu);
        connect(
            action, &QAction::triggered,
            this, [=]() {
                runComputation(computation);
            }
        );
        action->setEnabled(haveSelection && computation->canProcess());
        computeMenu->addAction(action);
    }

    auto detectBursts = new QAction("Detect bursts...", &menu);
    connect(
        detectBursts, &QAction::triggered,
        this, [=]() {
            emit detectBurstsRequested();
        }
    );
    menu.addAction(detectBursts);

    // Add action to export the selected samples into a file
    auto save = new QAction("Export samples to file...", &menu);
    connect(
        save, &QAction::triggered,
        this, [=]() {
            if (selectedPlot == spectrogramPlot) {
                exportSamples(spectrogramPlot->tunerEnabled() ? spectrogramPlot->output() : spectrogramPlot->input());
            } else {
                exportSamples(src);
            }
        }
    );
    menu.addAction(save);

    auto exportImage = new QAction("Export as image...", &menu);
    connect(
        exportImage, &QAction::triggered,
        this, [=]() {
            exportPlotImage(selectedPlot);
        }
    );
    menu.addAction(exportImage);

    // Add action to remove the selected plot
    auto rem = new QAction("Remove plot", &menu);
    connect(
        rem, &QAction::triggered,
        this, [=]() {
            plots.erase(it);
        }
    );
    // Don't allow remove the first plot (the spectrogram)
    rem->setEnabled(it != plots.begin());
    menu.addAction(rem);

    updateViewRange(false);
    if(menu.exec(event->globalPos()))
        updateView(false);
}

void PlotView::cursorsMoved()
{
    selectedSamples = {
        columnToSample(horizontalScrollBar()->value() + cursors.selection().minimum),
        columnToSample(horizontalScrollBar()->value() + cursors.selection().maximum)
    };

    computeResult.clear();
    updateStatusMessage();

    emitTimeSelection();
    viewport()->update();
}

void PlotView::emitTimeSelection()
{
    size_t sampleCount = selectedSamples.length();
    float selectionTime = sampleCount / (float)mainSampleSource->rate();
    emit timeSelectionChanged(selectionTime);
}

void PlotView::runComputation(std::shared_ptr<Computation> computation)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);

    QFutureWatcher<ComputationResult> watcher;
    QEventLoop waitLoop;
    connect(&watcher, &QFutureWatcher<ComputationResult>::finished, &waitLoop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([computation]() { return computation->process(); }));

    QProgressDialog busy(QString("%1...").arg(computation->name()), QString(), 0, 0, this);
    busy.setWindowModality(Qt::WindowModal);
    busy.setCancelButton(nullptr); // computations have no cancellation support
    QTimer showTimer;
    showTimer.setSingleShot(true);
    showTimer.setInterval(400);
    connect(&showTimer, &QTimer::timeout, &busy, [&busy]() { busy.show(); });
    showTimer.start();

    if (!watcher.isFinished())
        waitLoop.exec(QEventLoop::ExcludeUserInputEvents);

    busy.close();
    QApplication::restoreOverrideCursor();

    auto result = watcher.result();

    if (result.result && dynamic_cast<SymbolRateComputation *>(computation.get())) {
        double seconds = selectedSamples.length() / mainSampleSource->rate();
        int symbols = std::max(1, (int)std::lround(*result.result * seconds));
        cursors.setSegments(symbols);
        updateView();
        emit setSymbolCount(symbols);
        emitTimeSelection();
    }
    if (!result.statusMessage.isEmpty()) {
        computeResult = result.statusMessage;
        updateStatusMessage();
    }
}

void PlotView::selectSamples(size_t start, size_t end)
{
    if (mainSampleSource == nullptr || end <= start)
        return;

    selectedSamples = {start, end};

    // Center the view on the selection
    int center = sampleToColumn(start + (end - start) / 2);
    horizontalScrollBar()->setValue(center - viewport()->width() / 2);

    computeResult.clear();
    updateStatusMessage();
    updateView();
    emitTimeSelection();
}

void PlotView::enableCursors(bool enabled)
{
    cursorsEnabled = enabled;
    computeResult.clear();
    updateStatusMessage();
    if (enabled) {
        int margin = viewport()->rect().width() / 3;
        cursors.setSelection({viewport()->rect().left() + margin, viewport()->rect().right() - margin});
        cursorsMoved();
    }
    viewport()->update();
}

bool PlotView::viewportEvent(QEvent *event) {
    // Handle wheel events for zooming (before the parent's handler to stop normal scrolling)
    if (event->type() == QEvent::Wheel) {
        QWheelEvent *wheelEvent = (QWheelEvent*)event;
        if (QApplication::keyboardModifiers() & Qt::ControlModifier) {
            bool canZoomIn = zoomLevel < fftSize;
            bool canZoomOut = zoomLevel > 1;
            int delta = wheelEvent->angleDelta().y();
            if ((delta > 0 && canZoomIn) || (delta < 0 && canZoomOut)) {
                scrollZoomStepsAccumulated += delta;

                // `updateViewRange()` keeps the center sample in the same place after zoom. Apply
                // a scroll adjustment to keep the sample under the mouse cursor in the same place instead.
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
                zoomPos = wheelEvent->position().x();
#else
                zoomPos = wheelEvent->pos().x();
#endif
                zoomSample = columnToSample(horizontalScrollBar()->value() + zoomPos);
                if (scrollZoomStepsAccumulated >= 120) {
                    scrollZoomStepsAccumulated -= 120;
                    emit zoomIn();
                } else if (scrollZoomStepsAccumulated <= -120) {
                    scrollZoomStepsAccumulated += 120;
                    emit zoomOut();
                }
            }
            return true;
        }
    }

    // Pass mouse events to individual plot objects
    if (event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::MouseMove ||
        event->type() == QEvent::MouseButtonRelease) {

        QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);

        int plotY = -verticalScrollBar()->value();
        for (auto&& plot : plots) {
            auto mouse_event = QMouseEvent(
                event->type(),
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                QPoint(mouseEvent->position().x(), mouseEvent->position().y() - plotY),
#else
                QPoint(mouseEvent->pos().x(), mouseEvent->pos().y() - plotY),
#endif
                mouseEvent->button(),
                mouseEvent->buttons(),
                QApplication::keyboardModifiers()
            );
            bool result = plot->mouseEvent(
                event->type(),
                &mouse_event
            );
            if (result)
                return true;
            plotY += plot->height();
        }

        bool editMode = spectrogramPlot != nullptr && spectrogramPlot->isAnnotationEditMode();
        if (cursorsEnabled && !editMode)
            if (cursors.mouseEvent(event->type(), mouseEvent))
                return true;
    }

    if (event->type() == QEvent::Leave) {
        for (auto&& plot : plots) {
            plot->leaveEvent();
        }

        if (cursorsEnabled)
            cursors.leaveEvent();

        emit statusMessage(QString());
    }

    // Handle parent eveents
    return QGraphicsView::viewportEvent(event);
}

void PlotView::extractSymbols(std::shared_ptr<AbstractSampleSource> src,
                              bool toClipboard)
{
    if (!cursorsEnabled)
        return;
    auto floatSrc = std::dynamic_pointer_cast<SampleSource<float>>(src);
    if (!floatSrc)
        return;
    auto samples = floatSrc->getSamples(selectedSamples.minimum, selectedSamples.length());
    auto step = (float)selectedSamples.length() / cursors.segments();
    auto symbols = std::vector<float>();
    for (auto i = step / 2; i < selectedSamples.length(); i += step)
    {
        symbols.push_back(samples[i]);
    }
    if (!toClipboard) {
        for (auto f : symbols)
            std::cout << f << ", ";
        std::cout << std::endl << std::flush;
    } else {
        QClipboard *clipboard = QGuiApplication::clipboard();
        QString symbolText;
        QTextStream symbolStream(&symbolText);
        for (auto f : symbols)
            symbolStream << f << ", ";
        clipboard->setText(symbolText);
    }
}

void PlotView::exportSamples(std::shared_ptr<AbstractSampleSource> src)
{
    if (src->sampleType() == typeid(std::complex<float>)) {
        exportSamples<std::complex<float>>(src);
    } else {
        exportSamples<float>(src);
    }
}

template<typename SOURCETYPE>
void PlotView::exportSamples(std::shared_ptr<AbstractSampleSource> src)
{
    auto sampleSrc = std::dynamic_pointer_cast<SampleSource<SOURCETYPE>>(src);
    if (!sampleSrc) {
        return;
    }

    QFileDialog dialog(this);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter(getFileNameFilter<SOURCETYPE>());
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);

    QGroupBox groupBox("Selection To Export", &dialog);
    QVBoxLayout vbox(&groupBox);

    QRadioButton cursorSelection("Cursor Selection", &groupBox);
    QRadioButton currentView("Current View", &groupBox);
    QRadioButton completeFile("Complete File (Experimental)", &groupBox);

    if (cursorsEnabled) {
        cursorSelection.setChecked(true);
    } else {
        currentView.setChecked(true);
        cursorSelection.setEnabled(false);
    }

    vbox.addWidget(&cursorSelection);
    vbox.addWidget(&currentView);
    vbox.addWidget(&completeFile);
    vbox.addStretch(1);

    groupBox.setLayout(&vbox);

    QGridLayout *l = dialog.findChild<QGridLayout*>();
    l->addWidget(&groupBox, 4, 1);

    QGroupBox groupBox2("Decimation");
    QSpinBox decimation(&groupBox2);
    decimation.setMinimum(1);
    decimation.setValue(1 / sampleSrc->relativeBandwidth());

    QVBoxLayout vbox2;
    vbox2.addWidget(&decimation);

    groupBox2.setLayout(&vbox2);
    l->addWidget(&groupBox2, 4, 2);

    if (dialog.exec()) {
        QStringList fileNames = dialog.selectedFiles();

        size_t start, end;
        if (cursorSelection.isChecked()) {
            start = selectedSamples.minimum;
            end = start + selectedSamples.length();
        } else if(currentView.isChecked()) {
            start = viewRange.minimum;
            end = start + viewRange.length();
        } else {
            start = 0;
            end = sampleSrc->count();
        }

        std::ofstream os (fileNames[0].toStdString(), std::ios::binary);

        size_t index;
        // viewRange.length() is used as some less arbitrary step value
        size_t step = viewRange.length();

        QProgressDialog progress("Exporting samples...", "Cancel", start, end, this);
        progress.setWindowModality(Qt::WindowModal);
        for (index = start; index < end; index += step) {
            progress.setValue(index);
            if (progress.wasCanceled())
                break;

            size_t length = std::min(step, end - index);
            auto samples = sampleSrc->getSamples(index, length);
            if (samples != nullptr) {
                for (auto i = 0; i < length; i += decimation.value()) {
                    os.write((const char*)&samples[i], sizeof(SOURCETYPE));
                }
            }
        }
    }
}

void PlotView::exportPlotImage(Plot *plot)
{
    if (plot == nullptr) {
        return;
    }

    QFileDialog dialog(this);
    dialog.setWindowTitle("Export plot as image");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter("PNG image (*.png)");
    dialog.setDefaultSuffix("png");

    if (!dialog.exec()) {
        return;
    }

    QStringList fileNames = dialog.selectedFiles();
    if (fileNames.empty() || fileNames[0].isEmpty()) {
        return;
    }

    updateViewRange(false);

    QSize imageSize(viewport()->width(), plot->height());
    if (imageSize.width() <= 0 || imageSize.height() <= 0) {
        return;
    }

    QImage image(imageSize, QImage::Format_RGB32);
    image.fill(Qt::black);

    QPainter painter(&image);
    QRect rect(QPoint(0, 0), imageSize);
    plot->paintBack(painter, rect, viewRange);
    plot->paintMid(painter, rect, viewRange);
    plot->paintFront(painter, rect, viewRange);
    if (cursorsEnabled) {
        cursors.paintFront(painter, rect, viewRange);
    }
    painter.end();

    if (!image.save(fileNames[0], "PNG")) {
        QMessageBox::warning(
            this,
            "Export failed",
            QString("Could not write PNG image to %1").arg(fileNames[0])
        );
    }
}

void PlotView::invalidateEvent()
{
    horizontalScrollBar()->setMinimum(0);
    horizontalScrollBar()->setMaximum(sampleToColumn(mainSampleSource->count()));
}

void PlotView::repaint()
{
    viewport()->update();
}

void PlotView::setCursorSegments(int segments)
{
    // Calculate number of samples per segment
    float sampPerSeg = (float)selectedSamples.length() / cursors.segments();

    // Alter selection to keep samples per segment the same
    selectedSamples.maximum = selectedSamples.minimum + (segments * sampPerSeg + 0.5f);

    cursors.setSegments(segments);
    updateView();
    emitTimeSelection();
}

void PlotView::setFFTAndZoom(int size, int zoom)
{
    auto oldSamplesPerColumn = samplesPerColumn();

    // Set new FFT size
    fftSize = size;
    if (spectrogramPlot != nullptr)
        spectrogramPlot->setFFTSize(size);

    // Set new zoom level
    zoomLevel = zoom;
    if (spectrogramPlot != nullptr)
        spectrogramPlot->setZoomLevel(zoom);

    // Update horizontal (time) scrollbar
    horizontalScrollBar()->setSingleStep(10);
    horizontalScrollBar()->setPageStep(100);

    updateView(true, samplesPerColumn() < oldSamplesPerColumn);
}

void PlotView::setCenterFrequency(double frequency)
{
    Q_UNUSED(frequency);

    statusReadout.clear();
    updateStatusMessage();
    viewport()->update();
}

void PlotView::setFrequencyZoom(int zoomLevel)
{
    if (spectrogramPlot != nullptr)
        spectrogramPlot->setFrequencyZoomLevel(zoomLevel);

    updateView();
}

void PlotView::setPowerMin(int power)
{
    powerMin = power;
    if (spectrogramPlot != nullptr)
        spectrogramPlot->setPowerMin(power);
    updateView();
}

void PlotView::setPowerMax(int power)
{
    powerMax = power;
    if (spectrogramPlot != nullptr)
        spectrogramPlot->setPowerMax(power);
    updateView();
}

void PlotView::paintEvent(QPaintEvent *event)
{
    if (mainSampleSource == nullptr) return;

    QRect rect = QRect(0, 0, width(), height());
    QPainter painter(viewport());
    painter.fillRect(rect, Qt::black);


#define PLOT_LAYER(paintFunc)                                                   \
    {                                                                           \
        int y = -verticalScrollBar()->value();                                  \
        for (auto&& plot : plots) {                                             \
            QRect rect = QRect(0, y, width(), plot->height());                  \
            plot->paintFunc(painter, rect, viewRange);                          \
            y += plot->height();                                                \
        }                                                                       \
    }

    PLOT_LAYER(paintBack);
    PLOT_LAYER(paintMid);
    PLOT_LAYER(paintFront);
    bool editMode = spectrogramPlot != nullptr && spectrogramPlot->isAnnotationEditMode();
    if (cursorsEnabled && !editMode)
        cursors.paintFront(painter, rect, viewRange);

    if (timeScaleEnabled) {
        paintTimeScale(painter, rect, viewRange);
    }


#undef PLOT_LAYER
}

void PlotView::paintTimeScale(QPainter &painter, QRect &rect, range_t<size_t> sampleRange)
{
    float startTime = (float)sampleRange.minimum / sampleRate;
    float stopTime = (float)sampleRange.maximum / sampleRate;
    float duration = stopTime - startTime;

    if (duration <= 0)
        return;

    painter.save();

    QPen pen(Qt::white, 1, Qt::SolidLine);
    painter.setPen(pen);
    QFontMetrics fm(painter.font());

    int tickWidth = 80;
    int maxTicks = rect.width() / tickWidth;

    double durationPerTick = 10 * pow(10, floor(log(duration / maxTicks) / log(10)));

    double firstTick = int(startTime / durationPerTick) * durationPerTick;

    double tick = firstTick;

    while (tick <= stopTime) {

        size_t tickSample = tick * sampleRate;
        int tickLine = sampleToColumn(tickSample - sampleRange.minimum);

        char buf[128];
        snprintf(buf, sizeof(buf), "%.06f", tick);
        painter.drawLine(tickLine, 0, tickLine, 30);
        painter.drawText(tickLine + 2, 25, buf);

        tick += durationPerTick;
    }

    // Draw small ticks
    durationPerTick /= 10;
    firstTick = int(startTime / durationPerTick) * durationPerTick;
    tick = firstTick;
    while (tick <= stopTime) {

        size_t tickSample = tick * sampleRate;
        int tickLine = sampleToColumn(tickSample - sampleRange.minimum);

        painter.drawLine(tickLine, 0, tickLine, 10);
        tick += durationPerTick;
    }

    painter.restore();
}

int PlotView::plotsHeight()
{
    int height = 0;
    for (auto&& plot : plots) {
        height += plot->height();
    }
    return height;
}

void PlotView::resizeEvent(QResizeEvent * event)
{
    updateView();
}

size_t PlotView::samplesPerColumn()
{
    return fftSize / zoomLevel;
}

void PlotView::scrollContentsBy(int dx, int dy)
{
    updateView();
}

void PlotView::showEvent(QShowEvent *event)
{
    // Intentionally left blank. See #171
}

void PlotView::updateViewRange(bool reCenter)
{
    // Update current view
    auto start = columnToSample(horizontalScrollBar()->value());
    viewRange = {start, std::min(start + columnToSample(width()), mainSampleSource->count())};

    // Adjust time offset to zoom around central sample
    if (reCenter) {
        horizontalScrollBar()->setValue(
            sampleToColumn(zoomSample) - zoomPos
        );
    }
    zoomSample = viewRange.minimum + viewRange.length() / 2;
    zoomPos = width() / 2;
}

void PlotView::updateView(bool reCenter, bool expanding)
{
    if (!expanding) {
        updateViewRange(reCenter);
    }
    horizontalScrollBar()->setMaximum(std::max(0, sampleToColumn(mainSampleSource->count()) - width()));
    verticalScrollBar()->setMaximum(std::max(0, plotsHeight() - viewport()->height()));
    if (expanding) {
        updateViewRange(reCenter);
    }

    // Update cursors
    range_t<int> newSelection = {
        sampleToColumn(selectedSamples.minimum) - horizontalScrollBar()->value(),
        sampleToColumn(selectedSamples.maximum) - horizontalScrollBar()->value()
    };
    cursors.setSelection(newSelection);

    // Re-paint
    viewport()->update();
}

void PlotView::setSampleRate(double rate)
{
    sampleRate = rate;

    if (spectrogramPlot != nullptr)
        spectrogramPlot->setSampleRate(rate);

    emitTimeSelection();
}

void PlotView::enableScales(bool enabled)
{
    timeScaleEnabled = enabled;

    if (spectrogramPlot != nullptr)
        spectrogramPlot->enableScales(enabled);

    viewport()->update();
}

void PlotView::enableAnnotations(bool enabled)
{
    if (spectrogramPlot != nullptr)
        spectrogramPlot->enableAnnotations(enabled);

    viewport()->update();
}

void PlotView::enableAnnotationEditMode(bool enabled)
{
    if (spectrogramPlot != nullptr)
        spectrogramPlot->setAnnotationEditMode(enabled);

    viewport()->update();
}

void PlotView::enableAnnotationCommentsTooltips(bool enabled)
{
    annotationCommentsEnabled = enabled;

    viewport()->update();
}

int PlotView::sampleToColumn(size_t sample)
{
    return sample / samplesPerColumn();
}

size_t PlotView::columnToSample(int col)
{
    return col * samplesPerColumn();
}
