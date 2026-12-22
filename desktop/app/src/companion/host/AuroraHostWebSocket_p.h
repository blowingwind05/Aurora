// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "HostCompanionServer.h"
#include "aurora_clipboard.h"
#include "../../../../runtime/host/aurora_ws.h"
#include <QFutureInterface>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSslSocket>
#include <QTimer>
#include <QUuid>
#include <utility>

namespace Aurora::Host {
namespace ws = aurora::ws;

inline std::string_view viewBytes(const QByteArray &b)
{
    return {b.constData(), size_t(b.size())};
}

inline bool writeWire(QSslSocket *s, const std::string &bytes)
{
    if (s->bytesToWrite() + s->encryptedBytesToWrite() > 24 * 1024 * 1024 ||
        s->write(bytes.data(), qint64(bytes.size())) != qint64(bytes.size())) {
        s->abort();
        return false;
    }
    return true;
}

struct CompanionWire {
    bool upgraded = false;
    ws::Reader reader{true};
    bool fragmented = false;
};

// One endpoint has one current offer. Serialize GUI exchanges, including
// internal reads: once pulled, v2 emits another block on *any* exchange.
class HostCompanionServer::Subscription final : public QObject {
public:
    Subscription(HostCompanionServer *server, QSslSocket *control, QTimer *drain, QTimer *deadline)
        : QObject(control), server_(server), control_(control), drain_(drain), deadline_(deadline)
    {
        connect(&poll_, &QTimer::timeout, this, [this] { pump(true); });
    }

    void stop()
    {
        poll_.stop();
        session_.reset();
        token_.clear();
        cleanup_.clear();
        resetOffer();
    }

    void request(bool subscribe, const QJsonValue &id, const QJsonValue &params)
    {
        drain_->blockSignals(true);
        id_ = id;
        params_ = params.toObject();
        if (subscribe) {
            if (!params.isObject() || !params_.isEmpty()) return reply({{"ok",false}});
            stop();
            session_ = std::make_shared<ClipboardSession>();
            // Establish the revision baseline before acknowledging subscription.
            params_ = {{"stop",true}};
        } else if (params_.value("stop").toBool()) {
            stop();
            return reply({{"ok",true}});
        } else if (!session_ || token_.isEmpty()) {
            return reply({{"ok",false}});
        } else if (params_.contains("pull")) {
            // A receiver may signal intent first. Only GET advances the source.
            return reply({{"ok",params_.size() == 1 && !upload_ && !offer_.isEmpty() &&
                                params_.value("pull") == offer_}});
        } else if (!translateRequest()) {
            return reply({{"ok",false}});
        }
        if (!subscribe && bulk_ && !upload_ && !params_.contains("offer") &&
            !params_.value("cancel").toBool() && params_.value("reject") != offer_)
            return reply({{"ok",true}});
        pending_ = true;
        pump();
    }

    bool attach(QSslSocket *s, const ws::Http &h, QTimer *idle, QTimer *deadline)
    {
        if (token_.isEmpty() || h.session != token_.toStdString() ||
            !available_ || bulk_ || h.path != "/clipboard/" + offer_.toStdString() ||
            h.method != (upload_ ? "PUT" : "GET") || h.length != (upload_ ? size_ : 0) ||
            uint64_t(s->bytesAvailable()) > h.length ||
            s->peerCertificate() != control_->peerCertificate() ||
            server_->sockets_.value(s) != server_->sockets_.value(control_) || !authorized())
            return false;

        available_ = false;
        if (!size_) {
            if (writeWire(s,ws::response(200,0))) s->disconnectFromHost();
            return true;
        }
        bulk_ = s;
        idle_ = idle;
        transferDeadline_ = deadline;
        s->setReadBufferSize(2 * ACB_BLOCK_BYTES);
        connect(s, &QSslSocket::disconnected, this, [this,s] {
            if (bulk_ != s) return;
            cleanup_ = offer_;
            bulk_ = nullptr;
            resetOffer();
            pump();
        });
        connect(s, &QSslSocket::readyRead, this, [this,s] {
            if (bulk_ == s) pump();
        });
        connect(s, &QSslSocket::encryptedBytesWritten, this, [this,s](qint64) {
            if (bulk_ == s && !upload_) pump();
        }, Qt::QueuedConnection);
        pump();
        return true;
    }

private:
    bool authorized() const
    {
        auto scope = server_->sockets_.value(control_);
        return control_->state() == QAbstractSocket::ConnectedState &&
               server_->sockets_.contains(control_) &&
               server_->paired(control_->peerCertificate(), false, &scope);
    }

    bool translateRequest()
    {
        for (auto it = params_.constBegin(); it != params_.constEnd(); ++it) {
            const auto name = it.key();
            if (name == "cancel" || name == "stop") {
                if (!it.value().isBool()) return false;
            } else if (name == "applied" || name == "reject" || name == "offered") {
                const auto id = it.value().toString();
                if (!ws::uuid(id.toStdString()) || QUuid(id).isNull()) return false;
                if (name == "applied" && id == offer_ && (upload_ || offset_ != size_)) return false;
            } else if (name != "offer") return false; // No v2 pulls or chunks on WSS.
        }
        if (!params_.contains("offer")) return true;
        auto offer = params_.value("offer").toObject();
        const auto id = offer.value("id").toString();
        const auto kind = offer.value("kind").toString();
        const double size = offer.value("size").toDouble(-1);
        if (!ws::uuid(id.toStdString()) || QUuid(id).isNull() || size < 0 ||
            size > (16LL << 30) || qint64(size) != size) return false;
        if (kind == "text") {
            if (offer.size() != 4 || !offer.value("text").isString()) return false;
            const auto bytes = offer.take("text").toString().toUtf8();
            if (bytes.isEmpty() || bytes.size() != size ||
                !aurora_clipboard_valid_text(bytes.constData(), bytes.size())) return false;
            offer.insert("inline", QString::fromLatin1(bytes.toBase64()));
            params_.insert("offer", offer);
            return true;
        }
        if (kind == "png") return offer.size() == 3 && size > 0 && size <= ACB_PNG_BYTES;
        if (kind != "files" || offer.size() != 4) return false;
        const auto entries = offer.value("entries").toArray();
        if (entries.isEmpty() || entries.size() > 1024) return false;
        for (const auto &value : entries) {
            const auto entry = value.toObject();
            if (entry.size() != 3 || !entry.value("path").isString() ||
                !entry.value("dir").isBool() || !entry.value("size").isDouble()) return false;
        }
        return true; // The endpoint validates sizes, paths and the manifest total.
    }

    void send(const QJsonObject &message)
    {
        const auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact);
        if (bytes.size() > ClipboardFrameLimit) control_->abort();
        else writeWire(control_, ws::frame(1, viewBytes(bytes)));
    }

    void reply(const QJsonObject &result)
    {
        if (!id_.isUndefined()) send({{"jsonrpc","2.0"},{"id",id_},{"result",result}});
        deadline_->stop();
        drain_->blockSignals(false);
        if (control_->bytesAvailable()) drain_->start(0);
    }

    void resetOffer()
    {
        auto *s = bulk_.data();
        bulk_ = nullptr;
        available_ = false;
        offer_.clear();
        image_.clear();
        offset_ = size_ = 0;
        if (s) s->abort();
    }

    void finishUpload(bool ok)
    {
        QJsonObject result{{"ok",ok}};
        if (ok) result.insert("applied",offer_);
        const auto json = QJsonDocument(result).toJson(QJsonDocument::Compact);
        auto *s = bulk_.data();
        bulk_ = nullptr;
        resetOffer();
        if (writeWire(s, ws::response(200, json.size(), true) + json.toStdString()))
            s->disconnectFromHost();
    }

    void pump(bool poll = false)
    {
        if (busy_ || !session_) return;
        const bool request = pending_;
        QByteArray bytes;
        QJsonObject input;
        if (request) {
            pending_ = false;
            input = std::exchange(params_, QJsonObject{});
        } else if (!cleanup_.isEmpty()) {
            input.insert("reject", std::exchange(cleanup_, QString{}));
        } else if (bulk_ && !upload_) {
            if (bulk_->bytesAvailable()) return bulk_->abort();
            if (bulk_->bytesToWrite() + bulk_->encryptedBytesToWrite() >= ACB_BLOCK_BYTES) return;
            // Even a cached PNG goes through the GUI lock check before each write.
            if (!offset_) input.insert("pull",offer_);
        } else if (bulk_ && upload_) {
            // The endpoint validates/decompresses a complete PNG. Files instead
            // flow directly to the staging store in bounded, ordered blocks.
            const auto remaining = qint64(size_ - offset_);
            const auto count = png_ ? remaining : qMin<qint64>(remaining, ACB_BLOCK_BYTES);
            if (bulk_->bytesAvailable() > remaining - image_.size()) return bulk_->abort();
            if (png_ && bulk_->bytesAvailable()) {
                const auto before = image_.size() / ACB_BLOCK_BYTES;
                image_.append(bulk_->readAll());
                if (image_.size() / ACB_BLOCK_BYTES > before) {
                    if (!authorized()) return control_->abort();
                    idle_->start();
                    transferDeadline_->start();
                }
            }
            if ((png_ ? image_.size() : bulk_->bytesAvailable()) >= count) {
                if (png_) bytes.swap(image_);
                else bytes = bulk_->read(count);
                if (bytes.size() != count) return bulk_->abort();
                input.insert("chunk",QJsonObject{{"id",offer_},{"offset",double(offset_)}});
                offset_ += count;
            } else if (!poll) return;
        } else if (!poll) return;

        if (!authorized()) return control_->abort();
        busy_ = true;
        auto body = std::make_shared<QByteArray>(std::move(bytes));
        auto *watcher = new QFutureWatcher<QJsonObject>(this);
        const std::weak_ptr<ClipboardSession> current = session_;
        connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this,watcher,current,input,request,body] {
            watcher->deleteLater();
            if (!current.expired() && current.lock() == session_) {
                if (!authorized()) return control_->abort();
                process(input, watcher->result(), request, *body);
            }
            busy_ = false;
            pump();
        });
        QFutureInterface<QJsonObject> work;
        work.reportStarted();
        watcher->setFuture(work.future());
        if (!session_->submit(server_->platform_,input,[work](QJsonObject result) mutable {
                work.reportResult(result);
                work.reportFinished();
            }, body)) control_->abort();
    }

    void sendBlock(const QJsonObject &chunk, const QByteArray &bytes)
    {
        if (!bulk_ || upload_ || chunk.value("id") != offer_) return;
        if (chunk.value("offset").toDouble(-1) != double(offset_) ||
            (png_ ? (offset_ || uint64_t(bytes.size()) != size_) :
                    !acb_valid_chunk(size_, offset_, offset_, bytes.size()))) return bulk_->abort();
        if (!offset_ && !writeWire(bulk_, ws::response(200,size_))) return;
        if (png_) image_ = bytes;
        writeBody(bytes.constData(), qMin<qint64>(bytes.size(),ACB_BLOCK_BYTES));
    }

    void writeBody(const char *bytes, qint64 count)
    {
        auto *s = bulk_.data();
        if (s->write(bytes,count) != count) return s->abort();
        offset_ += count;
        idle_->start();
        transferDeadline_->start();
        if (offset_ == size_) {
            image_.clear();
            bulk_ = nullptr;
            s->disconnectFromHost();
        }
    }

    void process(const QJsonObject &input, QJsonObject result, bool request, const QByteArray &body)
    {
        if (!result.value("ok").toBool()) {
            if (bulk_ && upload_) finishUpload(false);
            stop();
            if (request || pending_) {
                pending_ = false;
                reply({{"ok",false}});
            }
            if (!request) send({{"jsonrpc","2.0"},{"method","clipboard.changed"},{"params",result}});
            return;
        }
        if (input.value("stop").toBool()) {
            token_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
            poll_.start(150);
            return reply({{"ok",true},{"session",token_}});
        }

        const auto chunk = result.take("chunk").toObject();
        if (bulk_ && upload_ && input.contains("chunk")) {
            idle_->start();
            transferDeadline_->start();
            if (offset_ == size_ || result.value("reject") == offer_) {
                const bool applied = result.value("applied") == offer_;
                if (applied) result.remove("applied");
                finishUpload(applied);
            }
        }
        if (input.value("cancel").toBool() || result.value("cancel").toBool() ||
            input.value("reject") == offer_ || input.value("applied") == offer_ ||
            result.value("reject") == offer_) resetOffer();

        if (result.contains("offer")) {
            resetOffer();
            auto offer = result.value("offer").toObject();
            const auto encoded = offer.take("inline").toString();
            if (offer.value("kind") == "text") {
                offer.insert("text",QString::fromUtf8(QByteArray::fromBase64(encoded.toLatin1())));
            } else {
                offer_ = offer.value("id").toString();
                png_ = offer.value("kind") == "png";
                size_ = uint64_t(offer.value("size").toDouble());
                upload_ = false;
                available_ = true;
            }
            result.insert("offer",offer);
        } else if (input.contains("offer")) {
            resetOffer();
            const auto offer = input.value("offer").toObject();
            const auto id = offer.value("id").toString();
            if (result.value("pull") == id || result.value("offered") == id) {
                offer_ = id;
                png_ = offer.value("kind") == "png";
                size_ = uint64_t(offer.value("size").toDouble());
                upload_ = true;
            }
        }
        if (upload_ && !offer_.isEmpty() && result.value("pull") == offer_) available_ = size_ > 0;
        if (!chunk.isEmpty()) sendBlock(chunk,body);
        else if (bulk_ && !upload_ && !image_.isEmpty() && !request)
            writeBody(image_.constData()+offset_, qMin<qint64>(size_-offset_,ACB_BLOCK_BYTES));
        if (request) reply(result);
        else if (result.size() > 1)
            send({{"jsonrpc","2.0"},{"method","clipboard.changed"},{"params",result}});
    }

    HostCompanionServer *server_;
    QSslSocket *control_;
    QTimer *drain_, *deadline_;
    QTimer poll_;
    std::shared_ptr<ClipboardSession> session_;
    QString token_, offer_, cleanup_;
    QJsonValue id_;
    QJsonObject params_;
    QByteArray image_;
    bool png_ = false;
    bool busy_ = false, pending_ = false, upload_ = false, available_ = false;
    QPointer<QSslSocket> bulk_;
    QTimer *idle_ = nullptr, *transferDeadline_ = nullptr;
    uint64_t size_ = 0, offset_ = 0;
};
} // namespace Aurora::Host
