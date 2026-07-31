/*
 *  Copyright (C) 2015, Mike Walters <mike@flomp.net>
 *  Copyright (C) 2015, Jared Boone <jared@sharebrained.com>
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

#include "inputsource.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <stdexcept>
#include <algorithm>

#include <QFileInfo>

#include <QElapsedTimer>
#include <QPainter>
#include <QPaintEvent>
#include <QPixmapCache>
#include <QRect>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QSet>


class ComplexF32SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(std::complex<float>);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const std::complex<float>*>(src);
        std::copy(&s[start], &s[start + length], dest);
    }
};

class ComplexF64SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(std::complex<double>);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const std::complex<double>*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const std::complex<double>& v) -> std::complex<float> {
                return { static_cast<float>(v.real()) , static_cast<float>(v.imag()) };
            }
        );
    }
};

class ComplexS32SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(std::complex<int32_t>);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const std::complex<int32_t>*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const std::complex<int32_t>& v) -> std::complex<float> {
                const float k = 1.0f / 2147483648.0f;
                return { v.real() * k, v.imag() * k };
            }
        );
    }
};

class ComplexS16SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(std::complex<int16_t>);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const std::complex<int16_t>*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const std::complex<int16_t>& v) -> std::complex<float> {
                const float k = 1.0f / 32768.0f;
                return { v.real() * k, v.imag() * k };
            }
        );
    }
};

class ComplexS8SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(std::complex<int8_t>);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const std::complex<int8_t>*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const std::complex<int8_t>& v) -> std::complex<float> {
                const float k = 1.0f / 128.0f;
                return { v.real() * k, v.imag() * k };
            }
        );
    }
};

class ComplexU8SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(std::complex<uint8_t>);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const std::complex<uint8_t>*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const std::complex<uint8_t>& v) -> std::complex<float> {
                const float k = 1.0f / 128.0f;
                return { (v.real() - 127.4f) * k, (v.imag() - 127.4f) * k };
            }
        );
    }
};

class RealF32SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(float);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const float*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const float& v) -> std::complex<float> {
                return {v, 0.0f};
            }
        );
    }
};

class RealF64SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(double);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const double*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const double& v) -> std::complex<float> {
                return {static_cast<float>(v), 0.0f};
            }
        );
    }
};

class RealS16SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(int16_t);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const int16_t*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const int16_t& v) -> std::complex<float> {
                const float k = 1.0f / 32768.0f;
                return { v * k, 0.0f };
            }
        );
    }
};

class RealS8SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(int8_t);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const int8_t*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const int8_t& v) -> std::complex<float> {
                const float k = 1.0f / 128.0f;
                return { v * k, 0.0f };
            }
        );
    }
};

class RealU8SampleAdapter : public SampleAdapter {
public:
    size_t sampleSize() override {
        return sizeof(uint8_t);
    }

    void copyRange(const void* const src, size_t start, size_t length, std::complex<float>* const dest) override {
        auto s = reinterpret_cast<const uint8_t*>(src);
        std::transform(&s[start], &s[start + length], dest,
            [](const uint8_t& v) -> std::complex<float> {
                const float k = 1.0f / 128.0f;
                return { (v - 127.4f) * k, 0 };
            }
        );
    }
};

InputSource::InputSource()
{
}

InputSource::~InputSource()
{
    cleanup();
}

void InputSource::cleanup()
{
    if (mmapData != nullptr) {
        inputFile->unmap(mmapData);
        mmapData = nullptr;
    }

    if (inputFile != nullptr) {
        delete inputFile;
        inputFile = nullptr;
    }
}

QJsonObject InputSource::readMetaData(const QString &filename)
{
    QFile datafile(filename);
    if (!datafile.open(QFile::ReadOnly | QIODevice::Text)) {
        throw std::runtime_error("Error while opening meta data file: " + datafile.errorString().toStdString());
    }

    QJsonDocument d = QJsonDocument::fromJson(datafile.readAll());
    datafile.close();
    auto root = d.object();

    metadata = root;
    metaFilename = filename;

    if (!root.contains("global") || !root["global"].isObject()) {
        throw std::runtime_error("SigMF meta data is invalid (no global object found)");
    }

    auto global = root["global"].toObject();

    if (!global.contains("core:datatype") || !global["core:datatype"].isString()) {
        throw std::runtime_error("SigMF meta data does not specify a valid datatype");
    }


    auto datatype = global["core:datatype"].toString();
    if (datatype.compare("cf32_le") == 0) {
        sampleAdapter = std::make_unique<ComplexF32SampleAdapter>();
    } else if (datatype.compare("ci32_le") == 0) {
        sampleAdapter = std::make_unique<ComplexS32SampleAdapter>();
    } else if (datatype.compare("ci16_le") == 0) {
        sampleAdapter = std::make_unique<ComplexS16SampleAdapter>();
    } else if (datatype.compare("ci8") == 0) {
        sampleAdapter = std::make_unique<ComplexS8SampleAdapter>();
    } else if (datatype.compare("cu8") == 0) {
        sampleAdapter = std::make_unique<ComplexU8SampleAdapter>();
    } else if (datatype.compare("rf32_le") == 0) {
        sampleAdapter = std::make_unique<RealF32SampleAdapter>();
        _realSignal = true;
    } else if (datatype.compare("ri16_le") == 0) {
        sampleAdapter = std::make_unique<RealS16SampleAdapter>();
        _realSignal = true;
    } else if (datatype.compare("ri8") == 0) {
        sampleAdapter = std::make_unique<RealS8SampleAdapter>();
        _realSignal = true;
    } else if (datatype.compare("ru8") == 0) {
        sampleAdapter = std::make_unique<RealU8SampleAdapter>();
        _realSignal = true;
    } else {
        throw std::runtime_error("SigMF meta data specifies unsupported datatype");
    }
    this->datatype = datatype;

    if (global.contains("core:sample_rate") && global["core:sample_rate"].isDouble()) {
        setSampleRate(global["core:sample_rate"].toDouble());
    }


    frequency = 0.0;
    if (root.contains("captures") && root["captures"].isArray()) {
        auto captures = root["captures"].toArray();

        for (auto capture_ref : captures) {
            if (capture_ref.isObject()) {
                auto capture = capture_ref.toObject();
                if (capture.contains("core:frequency") && capture["core:frequency"].isDouble()) {
                    frequency = capture["core:frequency"].toDouble();
                }
            } else {
                throw std::runtime_error("SigMF meta data is invalid (invalid capture object)");
            }
        }
    }

    if(root.contains("annotations") && root["annotations"].isArray()) {

        size_t offset = 0;

        if (global.contains("core:offset")) {
            offset = global["core:offset"].toDouble();
        }

        static const QSet<QString> managedKeys = {
            "core:sample_start", "core:sample_count",
            "core:freq_lower_edge", "core:freq_upper_edge",
            "core:label", "core:description", "core:comment", "core:uuid",
        };

        auto annotations = root["annotations"].toArray();

        for (auto annotation_ref : annotations) {
            if (annotation_ref.isObject()) {
                auto sigmf_annotation = annotation_ref.toObject();

                const size_t sample_start = sigmf_annotation["core:sample_start"].toDouble();

                if (sample_start < offset)
                    continue;

                const size_t rel_sample_start = sample_start - offset;

                // A missing core:sample_count means "to the end of the capture".
                // The end is only known once the data file is sized, so leave
                // the range open here and resolve it in openFile().
                const bool hasSampleCount = sigmf_annotation.contains("core:sample_count");
                size_t sample_end = rel_sample_start;
                if (hasSampleCount) {
                    const size_t sample_count = sigmf_annotation["core:sample_count"].toDouble();
                    if (sample_count > 0)
                        sample_end = rel_sample_start + sample_count - 1;
                }
                auto sampleRange = range_t<size_t>{rel_sample_start, sample_end};

                const bool hasFrequencyRange = sigmf_annotation.contains("core:freq_lower_edge")
                    && sigmf_annotation.contains("core:freq_upper_edge");
                const double freq_lower_edge = sigmf_annotation["core:freq_lower_edge"].toDouble();
                const double freq_upper_edge = sigmf_annotation["core:freq_upper_edge"].toDouble();
                auto frequencyRange = range_t<double>{freq_lower_edge, freq_upper_edge};

                auto label = sigmf_annotation["core:label"].toString();
                if (label.isEmpty()) {
                    label = sigmf_annotation["core:description"].toString();
                }

                auto comment = sigmf_annotation["core:comment"].toString();
                auto uuid = sigmf_annotation["core:uuid"].toString();

                QJsonObject extras;
                for (auto it = sigmf_annotation.begin(); it != sigmf_annotation.end(); ++it) {
                    if (!managedKeys.contains(it.key()))
                        extras.insert(it.key(), it.value());
                }

                annotationList.emplace_back(sampleRange, frequencyRange, label, comment);
                auto &annotation = annotationList.back();
                annotation.uuid = uuid;
                annotation.extras = extras;
                annotation.hasSampleCount = hasSampleCount;
                annotation.hasFrequencyRange = hasFrequencyRange;
            }
        }
    }

    return root;
}

void InputSource::openFile(const char *filename)
{
    QFileInfo fileInfo(filename);
    std::string suffix = std::string(fileInfo.suffix().toLower().toUtf8().constData());
    if (_fmt != "") { suffix = _fmt; } // allow fmt override
    if ((suffix == "cfile") || (suffix == "cf32")  || (suffix == "fc32")) {
        sampleAdapter = std::make_unique<ComplexF32SampleAdapter>();
        datatype = "cf32_le";
    }
    else if ((suffix == "cf64")  || (suffix == "fc64")) {
        sampleAdapter = std::make_unique<ComplexF64SampleAdapter>();
        datatype = "cf64_le";
    }
    else if ((suffix == "cs32") || (suffix == "sc32") || (suffix == "c32")) {
        sampleAdapter = std::make_unique<ComplexS32SampleAdapter>();
        datatype = "ci32_le";
    }
    else if ((suffix == "cs16") || (suffix == "sc16") || (suffix == "c16")) {
        sampleAdapter = std::make_unique<ComplexS16SampleAdapter>();
        datatype = "ci16_le";
    }
    else if ((suffix == "cs8") || (suffix == "sc8") || (suffix == "c8")) {
        sampleAdapter = std::make_unique<ComplexS8SampleAdapter>();
        datatype = "ci8";
    }
    else if ((suffix == "cu8") || (suffix == "uc8")) {
        sampleAdapter = std::make_unique<ComplexU8SampleAdapter>();
        datatype = "cu8";
    }
    else if (suffix == "f32") {
        sampleAdapter = std::make_unique<RealF32SampleAdapter>();
        datatype = "rf32_le";
        _realSignal = true;
    }
    else if (suffix == "f64") {
        sampleAdapter = std::make_unique<RealF64SampleAdapter>();
        datatype = "rf64_le";
        _realSignal = true;
    }
    else if (suffix == "s16") {
        sampleAdapter = std::make_unique<RealS16SampleAdapter>();
        datatype = "ri16_le";
        _realSignal = true;
    }
    else if (suffix == "s8") {
        sampleAdapter = std::make_unique<RealS8SampleAdapter>();
        datatype = "ri8";
        _realSignal = true;
    }
    else if (suffix == "u8") {
        sampleAdapter = std::make_unique<RealU8SampleAdapter>();
        datatype = "ru8";
        _realSignal = true;
    }
    else {
        sampleAdapter = std::make_unique<ComplexF32SampleAdapter>();
        datatype = "cf32_le";
    }

    annotationList.clear();
    metadata = QJsonObject();
    metaFilename.clear();
    dataFilename.clear();

    QString resolvedDataFilename;

    if (suffix == "sigmf-meta" || suffix == "sigmf-data" || suffix == "sigmf-") {
        resolvedDataFilename = fileInfo.path() + "/" + fileInfo.completeBaseName() + ".sigmf-data";
        QString resolvedMetaFilename = fileInfo.path() + "/" + fileInfo.completeBaseName() + ".sigmf-meta";
        auto metaData = readMetaData(resolvedMetaFilename);
        QFile datafile(resolvedDataFilename);
        if (!datafile.open(QFile::ReadOnly | QIODevice::Text)) {
            auto global = metaData["global"].toObject();
            if (global.contains("core:dataset")) {
                auto datasetfilename = global["core:dataset"].toString();
                if(QFileInfo(datasetfilename).isAbsolute()){
                    resolvedDataFilename = datasetfilename;
                }
                else{
                    resolvedDataFilename = fileInfo.path() + "/" + datasetfilename;
                }
            }
        }
    }
    else if (suffix == "sigmf") {
        throw std::runtime_error("SigMF archives are not supported. Consider extracting a recording.");
    }
    else {
        resolvedDataFilename = filename;
    }

    auto file = std::make_unique<QFile>(resolvedDataFilename);
    if (!file->open(QFile::ReadOnly)) {
        throw std::runtime_error(file->errorString().toStdString());
    }

    auto size = file->size();
    sampleCount = size / sampleAdapter->sampleSize();

    if (sampleCount > 0) {
        for (auto &annotation : annotationList) {
            if (!annotation.hasSampleCount)
                annotation.sampleRange.maximum = sampleCount - 1;
        }
    }

    auto data = file->map(0, size);
    if (data == nullptr)
        throw std::runtime_error("Error mmapping file");

    cleanup();

    inputFile = file.release();
    mmapData = data;
    // Only record the data path once the file has actually opened.
    dataFilename = resolvedDataFilename;

    invalidate();
}

static bool followsSigmfNamingConvention(const QString &dataPath, const QString &metaPath)
{
    QFileInfo dataInfo(dataPath);
    QFileInfo metaInfo(metaPath);
    if (dataInfo.absolutePath() != metaInfo.absolutePath())
        return false;

    const QString dataName = dataInfo.fileName();
    const QString metaName = metaInfo.fileName();
    if (!dataName.endsWith(".sigmf-data") || !metaName.endsWith(".sigmf-meta"))
        return false;

    const QString dataBase = dataName.chopped(QStringLiteral(".sigmf-data").size());
    const QString metaBase = metaName.chopped(QStringLiteral(".sigmf-meta").size());
    return !dataBase.isEmpty() && dataBase == metaBase;
}

QString InputSource::suggestedMetaFilename() const
{
    if (!metaFilename.isEmpty())
        return metaFilename;
    if (dataFilename.isEmpty())
        return QString();
    QFileInfo info(dataFilename);
    return info.path() + "/" + info.completeBaseName() + ".sigmf-meta";
}

void InputSource::saveMetaData(const QString &filename)
{
    if (dataFilename.isEmpty())
        throw std::runtime_error("No data file loaded");

    QJsonObject root = metadata;
    if (root.isEmpty()) {
        QJsonObject global;
        global["core:datatype"] = datatype;
        global["core:version"] = "1.2.0";
        if (sampleRate > 0.0)
            global["core:sample_rate"] = sampleRate;
        root["global"] = global;

        QJsonObject capture;
        capture["core:sample_start"] = 0;
        if (frequency != 0.0)
            capture["core:frequency"] = frequency;
        QJsonArray captures;
        captures.append(capture);
        root["captures"] = captures;
    }

    size_t offset = 0;
    auto global = root["global"].toObject();
    if (global.contains("core:offset"))
        offset = global["core:offset"].toDouble();

    // Emit core:dataset only when the (data file, chosen meta file) pair breaks
    // the SigMF naming convention; otherwise the data file is found by name.
    if (followsSigmfNamingConvention(dataFilename, filename)) {
        global.remove("core:dataset");
    } else {
        QFileInfo dataInfo(dataFilename);
        QFileInfo metaInfo(filename);
        global["core:dataset"] = (dataInfo.absolutePath() == metaInfo.absolutePath())
            ? dataInfo.fileName()
            : dataInfo.absoluteFilePath();
    }
    root["global"] = global;

    std::vector<QJsonObject> objects;
    objects.reserve(annotationList.size());
    for (const auto &annotation : annotationList) {
        QJsonObject obj = annotation.extras;

        obj["core:sample_start"] = static_cast<double>(annotation.sampleRange.minimum + offset);

        if (annotation.hasSampleCount) {
            obj["core:sample_count"] = static_cast<double>(
                annotation.sampleRange.maximum - annotation.sampleRange.minimum + 1);
        } else {
            obj.remove("core:sample_count");
        }

        const double bandwidth = annotation.frequencyRange.maximum - annotation.frequencyRange.minimum;
        const bool fullBand = sampleRate > 0.0 && bandwidth >= sampleRate * (1.0 - 1e-6);
        if (annotation.hasFrequencyRange && !fullBand) {
            obj["core:freq_lower_edge"] = annotation.frequencyRange.minimum;
            obj["core:freq_upper_edge"] = annotation.frequencyRange.maximum;
        } else {
            obj.remove("core:freq_lower_edge");
            obj.remove("core:freq_upper_edge");
        }

        // Emptied fields are omitted rather than written as empty strings.
        if (!annotation.label.isEmpty())
            obj["core:label"] = annotation.label;
        else
            obj.remove("core:label");
        // core:description is a read-only fallback; never emit it.
        obj.remove("core:description");

        if (!annotation.comment.isEmpty())
            obj["core:comment"] = annotation.comment;
        else
            obj.remove("core:comment");

        if (!annotation.uuid.isEmpty())
            obj["core:uuid"] = annotation.uuid;
        else
            obj.remove("core:uuid");

        objects.push_back(obj);
    }

    std::stable_sort(objects.begin(), objects.end(),
        [](const QJsonObject &a, const QJsonObject &b) {
            return a["core:sample_start"].toDouble() < b["core:sample_start"].toDouble();
        });

    QJsonArray annotations;
    for (const auto &obj : objects)
        annotations.append(obj);
    root["annotations"] = annotations;

    QFile file(filename);
    if (!file.open(QFile::WriteOnly | QIODevice::Text)) {
        throw std::runtime_error("Error while opening meta data file for writing: "
            + file.errorString().toStdString());
    }
    file.write(QJsonDocument(root).toJson());
    file.close();

    metadata = root;
    metaFilename = filename;
    annotationsDirty = false;
}

void InputSource::setSampleRate(double rate)
{
    sampleRate = rate;
    invalidate();
}

void InputSource::setFrequency(double frequency)
{
    this->frequency = frequency;
}

double InputSource::rate()
{
    return sampleRate;
}

std::unique_ptr<std::complex<float>[]> InputSource::getSamples(size_t start, size_t length)
{
    if (inputFile == nullptr)
        return nullptr;

    if (mmapData == nullptr)
        return nullptr;

    if(start < 0 || length < 0)
        return nullptr;

    if (start + length > sampleCount)
        return nullptr;

    auto dest = std::make_unique<std::complex<float>[]>(length);
    sampleAdapter->copyRange(mmapData, start, length, dest.get());

    return dest;
}

void InputSource::setFormat(std::string fmt){
    _fmt = fmt;
}
