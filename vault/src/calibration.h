#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>

bool preferGpuFromReceipt(const QString &path, const QString &profile);

// Performance policy only. A receipt cannot disable request verification.
inline bool preferGpuForSelection(const QJsonObject &data, const QString &profile) {
    const auto rounds = data["rounds"].toArray();
    static const QRegularExpression digest(R"(\A[0-9a-f]{64}\z)");
    if (!digest.match(profile).hasMatch() || data["profile"].toString() != profile || data["case"] != "ninefold-bgv-4096-v1"
        || data["samples"].toInt() < 101 || rounds.size() != 3) return false;
    for (auto r : rounds) {
        const auto row = r.toObject();
        for (const auto metric : {"verified_ui", "end_to_end"}) {
            const auto cpu = row["lanes"].toObject()[metric].toArray();
            const auto gpu = row["cuda"].toObject()[metric].toArray();
            if (cpu.size() != 3 || gpu.size() != 3) return false;
            for (const auto &times : {cpu, gpu}) {
                if (!(times[0].toDouble() > 0 && times[0].toDouble() <= times[1].toDouble()
                      && times[1].toDouble() <= times[2].toDouble())) return false;
            }
            for (const int i : {0, 1}) {
                if (gpu.at(i).toDouble() >= 0.95 * cpu.at(i).toDouble()) return false;
            }
        }
    }
    return true;
}
