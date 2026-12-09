// Adapted from Omacut (https://github.com/omacom-io/omacut, commit d222d31),
// src/filepicker.h. MIT License, Copyright (c) 2026 David Heinemeier Hansson;
// see LICENSE. Changed to pick pictures, and animations as well as video.
#pragma once

#include <QObject>
#include <QString>

// Asks the user for a picture or an animation. Tests inject a fake; the app
// uses the portal.
class FilePicker : public QObject {
    Q_OBJECT

public:
    explicit FilePicker(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~FilePicker() = default;

    Q_INVOKABLE virtual void openImage() = 0;
    // A GIF, WebP, APNG or video: answered with animationPicked.
    Q_INVOKABLE virtual void openAnimation() = 0;

signals:
    void picked(const QString &path);
    void animationPicked(const QString &path);
    void failed(const QString &message);
};
