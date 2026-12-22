// SPDX-License-Identifier: GPL-3.0-only
#include "ClipboardFiles.h"
#include <QCoreApplication>
#include <QDir>
#include <QThread>
#include <qt_windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

namespace Aurora {
namespace {
struct Formats {
    CLIPFORMAT descriptor = CLIPFORMAT(RegisterClipboardFormat(CFSTR_FILEDESCRIPTORW));
    CLIPFORMAT contents = CLIPFORMAT(RegisterClipboardFormat(CFSTR_FILECONTENTS));
    CLIPFORMAT marker = CLIPFORMAT(RegisterClipboardFormatW(L"application/x-aurora-clip-id"));
    CLIPFORMAT effect = CLIPFORMAT(RegisterClipboardFormat(CFSTR_PREFERREDDROPEFFECT));
};

const Formats &formats()
{
    static const Formats ids;
    return ids;
}

template<class Interface, class Derived>
class ComObject : public Interface {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = --refs_;
        if (!remaining) delete static_cast<Derived *>(this);
        return remaining;
    }

private:
    std::atomic<ULONG> refs_{1};
};

// Both COM objects live in the GUI STA. Standard COM marshaling dispatches
// calls through its message pump. A nested Qt loop during fetch can reenter
// Read, so mark the attempt before invoking it. Keep the callback alive:
// it can own the staging directory backing the streams.
struct Offer {
    QList<ClipboardEntry> entries;
    Materialize fetch;
    QStringList paths;
    bool attempted = false;

    HRESULT ensureFiles()
    {
        auto *app = QCoreApplication::instance();
        if (!app || app->closingDown() || app->thread() != QThread::currentThread())
            return STG_E_REVERTED;
        if (!paths.isEmpty()) return S_OK;
        if (std::exchange(attempted, true)) return STG_E_READFAULT;
        auto result = fetch();
        if (result.size() != entries.size()) return STG_E_READFAULT;
        for (auto &path : result) {
            path = QDir::toNativeSeparators(path);
            // Only local drive paths supplied by the materializer. Never open
            // descriptor names, UNC/device paths or alternate data streams.
            if (path.size() < 3 || !QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ").contains(path.at(0).toUpper())
                || path.at(1) != ':'
                || path.at(2) != '\\' || path.indexOf(':', 2) >= 0 || path.contains(QChar::Null))
                return STG_E_INVALIDNAME;
        }
        paths = std::move(result);
        return S_OK;
    }
};

class FileStream final : public ComObject<IStream, FileStream> {
public:
    FileStream(std::shared_ptr<Offer> offer, int index, quint64 position = 0)
        : offer_(std::move(offer)), index_(index), position_(position) {}
    ~FileStream() { if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_ISequentialStream && id != IID_IStream)
            return E_NOINTERFACE;
        *out = static_cast<IStream *>(this);
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG count, ULONG *read) override
    {
        if (read) *read = 0;
        if (!count) return S_OK;
        if (!buffer) return STG_E_INVALIDPOINTER;
        if (position_ >= size()) return S_FALSE;
        if (file_ == INVALID_HANDLE_VALUE) {
            try {
                const HRESULT hr = offer_->ensureFiles();
                if (FAILED(hr)) return hr;
                const auto &path = offer_->paths.at(index_);
                const auto root = path.left(3);
                if (GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16())) == DRIVE_REMOTE)
                    return STG_E_ACCESSDENIED;
                HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                          FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                          FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
                BY_HANDLE_FILE_INFORMATION info{};
                if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info)
                    || info.nNumberOfLinks != 1
                    || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
                    || ((quint64(info.nFileSizeHigh) << 32) | info.nFileSizeLow) != size()) {
                    CloseHandle(file);
                    return STG_E_READFAULT;
                }
                file_ = file;
            } catch (...) {
                return STG_E_READFAULT;
            }
        }
        LARGE_INTEGER offset{};
        offset.QuadPart = qint64(position_);
        const DWORD wanted = DWORD((std::min)(quint64(count), size() - position_));
        DWORD actual = 0;
        if (!SetFilePointerEx(file_, offset, nullptr, FILE_BEGIN)
            || !ReadFile(file_, buffer, wanted, &actual, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        position_ += actual;
        if (read) *read = actual;
        if (actual != wanted) return STG_E_READFAULT;
        return actual == count ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER delta, DWORD origin, ULARGE_INTEGER *out) override
    {
        if (origin > STREAM_SEEK_END) return STG_E_INVALIDFUNCTION;
        const quint64 base = origin == STREAM_SEEK_CUR ? position_ : origin == STREAM_SEEK_END ? size() : 0;
        const quint64 next = base + quint64(delta.QuadPart);
        if (next > quint64((std::numeric_limits<qint64>::max)())) return STG_E_SEEKERROR;
        position_ = next;
        if (out) out->QuadPart = next;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CopyTo(IStream *dest, ULARGE_INTEGER count,
                                     ULARGE_INTEGER *read, ULARGE_INTEGER *written) override
    {
        if (read) read->QuadPart = 0;
        if (written) written->QuadPart = 0;
        if (!dest) return STG_E_INVALIDPOINTER;
        char buffer[16384];
        while (count.QuadPart) {
            ULONG got = 0, sent = 0;
            const HRESULT hr = Read(buffer, ULONG((std::min)(count.QuadPart, ULONGLONG(sizeof buffer))), &got);
            if (read) read->QuadPart += got;
            if (FAILED(hr)) return hr;
            if (!got) break;
            const HRESULT result = dest->Write(buffer, got, &sent);
            if (written) written->QuadPart += sent;
            if (FAILED(result)) return result;
            if (sent != got) return STG_E_MEDIUMFULL;
            count.QuadPart -= got;
            if (hr == S_FALSE) break;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD) override
    {
        if (!stat) return STG_E_INVALIDPOINTER;
        *stat = {};
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = size();
        stat->grfMode = STGM_READ;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream **out) override
    {
        if (!out) return E_POINTER;
        *out = new (std::nothrow) FileStream(offer_, index_, position_);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE Write(const void *, ULONG, ULONG *n) override
    { if (n) *n = 0; return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }

private:
    quint64 size() const { return quint64(offer_->entries.at(index_).size); }
    std::shared_ptr<Offer> offer_;
    int index_;
    quint64 position_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
};

class FileData final : public ComObject<IDataObject, FileData> {
public:
    FileData(const QList<ClipboardEntry> &entries, const QByteArray &marker, Materialize fetch)
        : offer_(std::make_shared<Offer>(Offer{entries, std::move(fetch), {}})), marker_(marker) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_IDataObject) return E_NOINTERFACE;
        *out = static_cast<IDataObject *>(this);
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET) return E_NOTIMPL;
        const auto &f = formats();
        const FORMATETC list[] = {
            {f.descriptor, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
            {f.contents, nullptr, DVASPECT_CONTENT, -1, TYMED_ISTREAM},
            {f.marker, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
            {f.effect, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
        };
        return SHCreateStdEnumFmtEtc(ARRAYSIZE(list), list, out);
    }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *fmt) override
    {
        if (!fmt) return E_POINTER;
        if (fmt->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
        const auto &f = formats();
        if (fmt->cfFormat == f.contents) {
            if (!(fmt->tymed & TYMED_ISTREAM)) return DV_E_TYMED;
            // -1 is the generic Shell format probe, not a file index.
            if (fmt->lindex == -1) return S_OK;
            return validFile(fmt->lindex) ? S_OK : DV_E_LINDEX;
        }
        if (fmt->cfFormat != f.descriptor && fmt->cfFormat != f.marker && fmt->cfFormat != f.effect)
            return DV_E_FORMATETC;
        if (fmt->lindex != -1) return DV_E_LINDEX;
        return fmt->tymed & TYMED_HGLOBAL ? S_OK : DV_E_TYMED;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC *fmt, STGMEDIUM *out) override
    {
        if (!out) return E_POINTER;
        *out = {};
        const HRESULT hr = QueryGetData(fmt);
        if (FAILED(hr)) return hr;
        const auto &f = formats();
        const auto &entries = offer_->entries;
        if (fmt->cfFormat == f.contents) {
            const LONG index = fmt->lindex == -1 && entries.size() == 1 ? 0 : fmt->lindex;
            if (!validFile(index)) return DV_E_LINDEX;
            out->pstm = new (std::nothrow) FileStream(offer_, index);
            if (!out->pstm) return E_OUTOFMEMORY;
            out->tymed = TYMED_ISTREAM;
            return S_OK;
        }

        const SIZE_T bytes = fmt->cfFormat == f.marker ? SIZE_T(marker_.size())
            : fmt->cfFormat == f.effect ? sizeof(DWORD)
            : offsetof(FILEGROUPDESCRIPTORW, fgd) + SIZE_T(entries.size()) * sizeof(FILEDESCRIPTORW);
        HGLOBAL block = GlobalAlloc(GHND, bytes);
        if (!block) return E_OUTOFMEMORY;
        void *memory = GlobalLock(block);
        if (!memory) {
            GlobalFree(block);
            return E_OUTOFMEMORY;
        }
        if (fmt->cfFormat == f.marker) {
            std::memcpy(memory, marker_.constData(), bytes);
        } else if (fmt->cfFormat == f.effect) {
            *static_cast<DWORD *>(memory) = DROPEFFECT_COPY;
        } else {
            auto *group = static_cast<FILEGROUPDESCRIPTORW *>(memory);
            group->cItems = UINT(entries.size());
            for (UINT i = 0; i < group->cItems; ++i) {
                const auto &entry = entries.at(int(i));
                auto &d = group->fgd[i];
                d.dwFlags = FD_ATTRIBUTES | FD_UNICODE;
                d.dwFileAttributes = entry.directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                if (!entry.directory) {
                    d.dwFlags |= FD_FILESIZE;
                    d.nFileSizeHigh = DWORD(quint64(entry.size) >> 32);
                    d.nFileSizeLow = DWORD(entry.size);
                }
                for (int j = 0; j < entry.path.size(); ++j) {
                    const auto ch = entry.path.at(j);
                    d.cFileName[j] = ch == '/' ? L'\\' : wchar_t(ch.unicode());
                }
            }
        }
        GlobalUnlock(block);
        out->tymed = TYMED_HGLOBAL;
        out->hGlobal = block;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *, FORMATETC *out) override
    { if (!out) return E_POINTER; out->ptd = nullptr; return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    bool validFile(LONG index) const
    {
        return index >= 0 && index < offer_->entries.size() && !offer_->entries.at(index).directory;
    }
    std::shared_ptr<Offer> offer_;
    QByteArray marker_;
};

struct OleApartment {
    HRESULT status = OleInitialize(nullptr);
    ~OleApartment() { if (SUCCEEDED(status)) OleUninitialize(); }
};
} // namespace

bool offerClipboardFiles(const QList<ClipboardEntry> &entries, const QByteArray &marker, Materialize materialize)
{
    auto *app = QCoreApplication::instance();
    if (!app || app->closingDown() || app->thread() != QThread::currentThread()
        || !materialize || marker.isEmpty() || entries.isEmpty() || entries.size() > INT_MAX
        || SIZE_T(entries.size()) > (SIZE_MAX - offsetof(FILEGROUPDESCRIPTORW, fgd)) / sizeof(FILEDESCRIPTORW))
        return false;
    for (const auto &entry : entries) {
        if (entry.path.isEmpty() || entry.path.size() >= MAX_PATH || entry.path.contains(QChar::Null)
            || (!entry.directory && entry.size < 0))
            return false;
    }
    static thread_local OleApartment apartment;
    if (FAILED(apartment.status)) return false;
    const auto &f = formats();
    if (!f.descriptor || !f.contents || !f.marker || !f.effect) return false;
    try {
        auto *data = new FileData(entries, marker, std::move(materialize));
        // OLE retains the object on success. Never flush delayed formats.
        const HRESULT hr = OleSetClipboard(data);
        data->Release();
        return SUCCEEDED(hr);
    } catch (...) {
        return false;
    }
}
} // namespace Aurora
