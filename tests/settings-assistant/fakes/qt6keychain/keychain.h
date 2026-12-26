#pragma once

#include <QHash>
#include <QObject>
#include <QTimer>

// Test double for the async job API used by ArrayConfigManager.
namespace QKeychain {
enum Error { NoError, EntryNotFound, AccessDenied };
struct Fixture {
  QHash<QString, QString> entries;
  int reads = 0, writes = 0, deletions = 0;
  bool failRead = false, failWrite = false, failDelete = false;
};
inline Fixture fixture;

class Job : public QObject {
  Q_OBJECT
public:
  explicit Job(const QString &service) : service(service) {}
  void setKey(const QString &value) { key = value; }
  void setInsecureFallback(bool enable) { fallback = enable; }
  Error error() const { return result; }
  QString errorString() const { return "fixture-denied-sensitive"; }
  void start() {
    if (fallback || service != "ZMinecraftLauncher" ||
        !key.startsWith("assistant:"))
      qFatal("Unexpected keychain request");
    QTimer::singleShot(0, this, [this] {
      result = run();
      emit finished(this);
      deleteLater();
    });
  }

signals:
  void finished(QKeychain::Job *);

protected:
  virtual Error run() = 0;
  QString key;

private:
  QString service;
  bool fallback = true;
  Error result = NoError;
};

class ReadPasswordJob final : public Job {
public:
  using Job::Job;
  QString textData() const { return value; }

private:
  Error run() override {
    ++fixture.reads;
    if (fixture.failRead)
      return AccessDenied;
    value = fixture.entries.value(key);
    return fixture.entries.contains(key) ? NoError : EntryNotFound;
  }
  QString value;
};

class WritePasswordJob final : public Job {
public:
  using Job::Job;
  void setTextData(const QString &data) { value = data; }

private:
  Error run() override {
    ++fixture.writes;
    if (fixture.failWrite)
      return AccessDenied;
    fixture.entries.insert(key, value);
    return NoError;
  }
  QString value;
};

class DeletePasswordJob final : public Job {
public:
  using Job::Job;

private:
  Error run() override {
    ++fixture.deletions;
    if (fixture.failDelete)
      return AccessDenied;
    return fixture.entries.remove(key) ? NoError : EntryNotFound;
  }
};
} // namespace QKeychain
