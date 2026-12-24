#pragma once

#include <QDir>
#include <QList>
#include <expected>

template<class T> class ArrayConfigManager;

// 启动器的本地收藏，不读写各实例的 servers.dat，也不探测服务器。
struct ServerBookmark {
    QString name;
    QString address;
    static void configureConfig(ArrayConfigManager<ServerBookmark> &manager);
    static std::expected<QString, QString> normalizeAddress(const QString &input);
};

class ServerBookmarks {
public:
    explicit ServerBookmarks(const QDir &directory) : file(directory.filePath("servers.json")) {}
    std::expected<void, QString> load();
    std::expected<void, QString> save(QList<ServerBookmark> candidate);
    const QList<ServerBookmark> &entries() const { return bookmarks; }

private:
    QString file;
    QList<ServerBookmark> bookmarks;
};
