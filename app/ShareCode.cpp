#include "ShareCode.h"

#include <QByteArray>
#include <QRegularExpression>

namespace sharecode {

namespace {
constexpr char kTag[] = "TOB1:";
}

QString encode(const nlohmann::json& build) {
    const std::string text = build.dump();
    const QByteArray packed = qCompress(QByteArray::fromStdString(text), 9);
    return QString(kTag) + QString::fromLatin1(packed.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

std::optional<nlohmann::json> decode(const QString& code) {
    QString c = code;
    c.remove(QRegularExpression("\\s"));
    if (!c.startsWith(kTag)) return std::nullopt;
    const auto bytes = QByteArray::fromBase64Encoding(c.mid(static_cast<qsizetype>(sizeof(kTag) - 1)).toLatin1(),
                                                      QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!bytes) return std::nullopt;
    const QByteArray text = qUncompress(*bytes);
    if (text.isEmpty()) return std::nullopt;
    try {
        nlohmann::json build = nlohmann::json::parse(text.toStdString());
        if (!build.is_object()) return std::nullopt;
        return build;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace sharecode
