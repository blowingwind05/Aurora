// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// HTTP/1.1 upgrade and RFC 6455 framing on an already authenticated TLS
// connection. Only one request per bulk connection; no extensions or proxies.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#ifdef QT_CORE_LIB
#include <QCryptographicHash>
#else
#include <openssl/evp.h>
#endif

namespace aurora::ws {
enum class Status { More, Ready, Error };
struct Http {
    std::string method, path, session, key;
    int status = 0;
    uint64_t length = 0;
};
inline bool uuid(std::string_view s) {
    if (s.size()!=36) return false;
    for (size_t i=0;i<s.size();++i) {
        if (i==8 || i==13 || i==18 || i==23) {
            if (s[i]!='-') return false;
        } else if (std::string_view("0123456789abcdefABCDEF").find(s[i])==s.npos) return false;
    }
    return true;
}
inline std::string acceptKey(std::string_view key) {
    const auto input = std::string(key)+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
#ifdef QT_CORE_LIB
    return QCryptographicHash::hash(QByteArray::fromStdString(input),QCryptographicHash::Sha1).toBase64().toStdString();
#else
    unsigned char digest[EVP_MAX_MD_SIZE], output[32];
    unsigned length=0;
    if (!EVP_Digest(input.data(),input.size(),digest,&length,EVP_sha1(),nullptr) || length!=20) return {};
    if (EVP_EncodeBlock(output,digest,20)!=28) return {};
    return std::string(reinterpret_cast<char*>(output),28);
#endif
}
inline std::string upgradeRequest(std::string_view host,std::string_view key) {
    return "GET /rpc HTTP/1.1\r\nHost: "+std::string(host)+
        "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: "+std::string(key)+"\r\n\r\n";
}
inline std::string upgradeResponse(std::string_view key) {
    return "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Accept: "+acceptKey(key)+"\r\n\r\n";
}
inline std::string request(std::string_view method,std::string_view host,std::string_view id,
                           std::string_view session,uint64_t length) {
    if (!uuid(id) || !uuid(session) || (method!="GET" && method!="PUT")) return {};
    return std::string(method)+" /clipboard/"+std::string(id)+" HTTP/1.1\r\nHost: "+std::string(host)+
        "\r\nX-Aurora-Session: "+std::string(session)+"\r\nConnection: close\r\nContent-Type: application/octet-stream\r\nContent-Length: "+std::to_string(length)+"\r\n\r\n";
}
inline std::string response(int status,uint64_t length,bool json=false) {
    return "HTTP/1.1 "+std::to_string(status)+(status==200?" OK":" Error")+
        "\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: "+
        (json?"application/json":"application/octet-stream")+"\r\nContent-Length: "+std::to_string(length)+"\r\n\r\n";
}
inline std::string lower(std::string_view s) {
    std::string r(s);
    for (auto &c:r) if(c>='A' && c<='Z') c=char(c+32);
    return r;
}
inline std::string_view trim(std::string_view v) {
    const auto p=v.find_first_not_of(" \t");
    return p==v.npos ? std::string_view{} : v.substr(p,v.find_last_not_of(" \t")-p+1);
}
inline bool hasUpgrade(std::string_view v) {
    while(!v.empty()) {
        const auto i=v.find(',');
        if(lower(trim(v.substr(0,i)))=="upgrade") return true;
        if(i==v.npos) break;
        v.remove_prefix(i+1);
    }
    return false;
}
inline Status parseHttp(std::string_view input,Http &out,size_t &consumed) {
    consumed=0;
    constexpr size_t limit=16384;
    const auto end=input.substr(0,limit).find("\r\n\r\n");
    if(end==input.npos) return input.size()>=limit?Status::Error:Status::More;
    auto headers=input.substr(0,end+2);
    auto line=[&]() {
        const auto i=headers.find("\r\n");
        auto v=headers.substr(0,i);
        headers.remove_prefix(i+2);
        return v;
    };
    Http h;
    auto start=line();
    const bool reply=start.substr(0,9)=="HTTP/1.1 ";
    if(reply) {
        if(start.size()<13 || start[12]!=' ') return Status::Error;
        for(auto c:start.substr(9,3)) {
            if(c<'0'||c>'9') return Status::Error;
            h.status=h.status*10+c-'0';
        }
    } else {
        if(start.size()<14 || start[3]!=' ' || start.substr(start.size()-9)!=" HTTP/1.1") return Status::Error;
        h.method=start.substr(0,3);
        h.path=start.substr(4,start.size()-13);
        if(h.method!="GET" && h.method!="PUT") return Status::Error;
        if(h.path!="/rpc" && (h.path.substr(0,11)!="/clipboard/" || !uuid(h.path.substr(11)))) return Status::Error;
    }
    bool length=false,host=false,upgrade=false,connection=false,version=false;
    while(!headers.empty()) {
        const auto field=line();
        const auto colon=field.find(':');
        if(!colon || colon==field.npos || field.substr(0,colon).find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=field.npos) return Status::Error;
        const auto name=lower(field.substr(0,colon));
        const auto value=trim(field.substr(colon+1));
        for(unsigned char c:value) if((c<32 && c!='\t') || c==127) return Status::Error;
        if(name=="transfer-encoding" || name=="expect") return Status::Error;
        if(name=="host") {
            if(host || value.empty()) return Status::Error;
            host=true;
        } else if(name=="content-length") {
            if(length || value.empty()) return Status::Error;
            length=true;
            for(auto c:value) {
                if(c<'0'||c>'9') return Status::Error;
                h.length=h.length*10+(c-'0');
                if(h.length>(uint64_t(16)<<30)) return Status::Error;
            }
        } else if(name=="x-aurora-session") {
            if(!h.session.empty() || !uuid(value)) return Status::Error;
            h.session=value;
        } else if(name=="upgrade") upgrade=lower(value)=="websocket";
        else if(name=="connection") connection=hasUpgrade(value);
        else if(name=="sec-websocket-version") version=value=="13";
        else if(name==(reply?"sec-websocket-accept":"sec-websocket-key")) {
            if(!h.key.empty() || value.size()!=(reply?28:24) ||
               value.substr(reply?27:22)!=(reply?"=":"==") ||
               value.substr(0,reply?27:22).find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ+/")!=value.npos)
                return Status::Error;
            h.key=value;
        } else if(reply && (name=="sec-websocket-extensions" || name=="sec-websocket-protocol")) return Status::Error;
    }
    if(!reply && !host) return Status::Error;
    if(reply ? h.status==101 : h.path=="/rpc") {
        if(!upgrade || !connection || h.key.empty() || h.length ||
           (!reply && (!version || h.method!="GET"))) return Status::Error;
    } else if(reply ? !length : (h.session.empty() || (h.method=="GET"? h.length!=0 : !length))) return Status::Error;
    out=std::move(h);
    consumed=end+4;
    return Status::Ready;
}

inline std::string frame(int opcode,std::string_view payload,std::optional<uint32_t> mask=std::nullopt) {
    std::string out;
    out.reserve(14+payload.size());
    out.push_back(char(128|opcode));
    const uint64_t n=payload.size();
    out.push_back(char((mask?128:0)|(n<126?n:n<=65535?126:127)));
    for(int i=n<126?-1:n<=65535?1:7;i>=0;--i) out.push_back(char(n>>(i*8)));
    if(mask) {
        for(int i=0;i<4;++i) out.push_back(char(*mask>>(i*8)));
        for(size_t i=0;i<n;++i) out.push_back(char(payload[i]^(*mask>>(8*(i%4)))));
    } else if(n) out.append(payload.data(),payload.size());
    return out;
}

class Reader {
    bool server_, fragmented_=false;
    std::string fragments_;
public:
    explicit Reader(bool server):server_(server) {}
    Status next(std::string_view input,size_t &consumed,int &opcode,std::string &payload) {
        consumed=0;
        opcode=0;
        payload.clear();
        if(input.size()<2) return Status::More;
        const auto *p=reinterpret_cast<const uint8_t*>(input.data());
        const bool fin=(p[0]&128)!=0, masked=(p[1]&128)!=0;
        const int op=p[0]&15;
        const auto code=p[1]&127;
        const bool control=op>=8;
        if((p[0]&112) || masked!=server_ ||
           (control ? (!fin || code>125 || op>10 || (op==8 && code==1)) :
             op!=(fragmented_?0:1))) return Status::Error;
        const size_t extra=code==126?2:code==127?8:0;
        const size_t header=2+extra+(masked?4:0);
        if(input.size()<header) return Status::More;
        uint64_t n=extra?0:code;
        for(size_t i=0;i<extra;++i) n=n*256+p[2+i];
        if((extra==2 && n<126) || (extra==8 && n<=65535) ||
           (!control && n>4*1024*1024-fragments_.size())) return Status::Error;
        if(n>input.size()-header) return Status::More;
        consumed=header+size_t(n);
        auto &dst=control || (fin && !fragmented_)?payload:fragments_;
        const auto offset=dst.size();
        dst.append(input.data()+header,size_t(n));
        if(masked) for(size_t i=0;i<n;++i) dst[offset+i]^=p[2+extra+i%4];
        if(!control) {
            if(fin && fragmented_) payload.swap(fragments_);
            fragmented_=!fin;
        }
        opcode=control?op:fin?1:0;
        return Status::Ready;
    }
};
} // namespace aurora::ws
