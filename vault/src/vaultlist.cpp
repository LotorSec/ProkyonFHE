#include "backend.h"
#include "driveidentity.h"

#include <QFileInfo>
#include <QSet>
#include <QtConcurrentRun>
#include <algorithm>

using Storage::State;

// This inventory is for display only. select(), unlock() and transfer() always
// use the live mount and their existing checks, never a label or catalog key.
void Backend::scanVaults() {
    const auto generation = ++m_inventoryGeneration;
    const auto devices = drives();
    const auto folders = m_catalog.folders();
    QSet<QString> mountedIds;
    for (auto it = folders.cbegin(); it != folders.cend(); ++it) mountedIds.insert(folderId(it.key()));
    for (const auto &d : devices) mountedIds.insert(d.toMap()["id"].toString());
    m_driveRecords.removeIf([&](auto it) { return !mountedIds.contains(it.key()); });
    m_inventory.removeIf([&](QHash<QString, InventoryItem>::iterator it) { return !mountedIds.contains(it.key()); });
    m_scanningDrives = !devices.isEmpty() || !folders.isEmpty();
    if (!m_scanningDrives) return;
    struct Inventory {
        QHash<QString, InventoryItem> vaults;
        QHash<QString, DriveRecord> drives;
    };
    auto *scan = new QFutureWatcher<Inventory>(this);
    connect(scan, &QFutureWatcher<Inventory>::finished, this, [this, scan, generation] {
        scan->deleteLater();
        if (generation != m_inventoryGeneration) return;
        m_scanningDrives = false;
        auto result = scan->result();
        m_inventory = std::move(result.vaults);
        // A routine refresh (e.g. returning from the file manager) must
        // not invalidate an unchanged confirmation. A remount, different
        // directory, marker, pairing or write access needs fresh consent.
        for (auto it = result.drives.begin(); it != result.drives.end(); ++it) {
            const auto prev = m_driveRecords.constFind(it.key());
            const auto &root = it->root;
            const bool same = prev != m_driveRecords.cend() && prev->root.root == root.root
                && prev->root.device == root.device && prev->root.inode == root.inode
                && prev->fingerprint == it->fingerprint && prev->status == it->status
                && prev->writable == it->writable;
            it->revision = same ? prev->revision : generation;
        }
        m_driveRecords = std::move(result.drives);
        updateVaultKeys();
        emit changed();
    });
    // Unselected USB media may be asleep. Don't block the UI while inspecting
    // vault metadata. A disconnect invalidates the complete snapshot.
    scan->setFuture(QtConcurrent::run([devices, folders, catalog=m_catalog, runtime=m_tools.runtime] {
        Inventory result;
        const auto pins = devices.isEmpty() ? VaultCatalog::DrivePins{} : catalog.drivePins();
        for (const auto &device : devices) {
            const auto d = device.toMap();
            const Storage::Location loc{d["path"].toString(), d["id"].toString()};
            const auto state = Storage::inspect(loc);
            const auto key = state == State::Ready ? VaultCatalog::keyFor(loc) : QString();
            if (!loc.current()) continue;
            result.vaults.insert(loc.mountId, {state, key});

            // A drive ID is independent of the vault, its label and the
            // backup destination. Merely discovering a drive is read-only.
            auto root = folderAt(loc.root, runtime);
            if (!root.inode || root.mountId != loc.mountId) continue;
            const auto probe = DriveIdentity::inspect(root);
            QString status;
            switch (probe.state) {
            case DriveIdentity::State::Invalid: status = "invalid"; break;
            case DriveIdentity::State::Permissions: status = "permissions"; break;
            case DriveIdentity::State::Unsupported: status = "unsupported"; break;
            case DriveIdentity::State::Missing: status = "unpaired"; break;
            case DriveIdentity::State::Present:
                status = pins.keys.contains(probe.fingerprint) ? "paired" : "unfamiliar";
                break;
            }
            if (status == "unpaired" || status == "unfamiliar") {
                if (!pins.available) status = "unavailable";
                else if (pins.full()) status = "full";
            }
            if (root.current())
                result.drives.insert(loc.mountId, {root, probe.fingerprint, status, d["writable"].toBool()});
        }
        for (auto it = folders.cbegin(); it != folders.cend(); ++it) {
            const auto folder = folderAt(it.key(), runtime);
            if (folder.inode && Storage::inspect(folder) == State::Ready && VaultCatalog::keyFor(folder) == it.value())
                result.vaults.insert(folderId(it.key()), {State::Ready, it.value(), QFileInfo(it.key()).isWritable()});
        }
        return result;
    }));
}

void Backend::updateVaultKeys() {
    m_homeKey = m_localState == State::Ready ? VaultCatalog::keyFor(m_home) : QString();
    if (folderVault() || external()) {
        m_selectedKey = m_state == State::Ready ? VaultCatalog::keyFor(m_selected) : QString();
        if (m_connected && (m_expectedKey.isEmpty() || m_selectedKey == m_expectedKey))
            m_inventory.insert(selectedId(), {m_state, m_selectedKey, m_writable});
    } else {
        m_selectedKey = m_homeKey;
    }
}

QString Backend::vaultStatus(State state, bool selected, bool writable) const {
    if (!known() || (mounted() && !m_ours)) return "unknown";
    if (selected && mounted()) return "open"; // Includes a failed lock and an active copy.
    if (selected && (m_action == Init || m_action == Open || m_action == Close || m_action == Restore))
        return "working";
    if (state == State::Invalid) return "unavailable";
    if (!writable) return "readonly";
    if (state == State::Missing) return "empty";
    return "locked";
}

QVariantMap Backend::vaultRecord(const QString &key, const QString &status) const {
    const auto metadata = m_catalog.entry(key);
    return {{"key", key}, {"status", status}, {"name", metadata.value("name").toString()},
            {"group", metadata.value("group").toString()}, {"pinned", metadata.value("pinned").toBool()}};
}

QVariantMap Backend::currentVault() const {
    // A view inherited from another session may not belong to the selected
    // device. Show the open view globally, without assigning it to a drive.
    const auto status = mounted() ? QStringLiteral("open")
        : !m_connected ? QStringLiteral("offline") : vaultStatus(m_state, true, m_writable);
    auto row = vaultRecord(m_selectedKey, status);
    row["label"] = label();
    if (external()) row["driveStatus"] = m_connected ? driveStatus(selectedId()) : QStringLiteral("offline");
    return row;
}

QVariantList Backend::vaults() const {
    QVariantList rows;
    QSet<QString> seen;
    auto append = [&](QVariantMap record, const QString &id, const QString &label, bool selected) {
        seen.insert(record.value("key").toString());
        record["id"] = id;
        record["label"] = label;
        record["selected"] = selected && (!mounted() || m_ours);
        rows.append(record);
    };
    const bool home = !external() && !folderVault();
    append(vaultRecord(m_homeKey, vaultStatus(m_localState, home, QFileInfo(m_home.root).isWritable())),
           {}, tr("This computer"), home);
    for (const auto &drive : drives()) {
        const auto d = drive.toMap();
        const auto id = d["id"].toString();
        const bool selected = external() && m_connected && id == selectedId();
        const auto found = m_inventory.constFind(id);
        auto record = found == m_inventory.cend() ? vaultRecord({}, "unknown") :
            vaultRecord(found->key, vaultStatus(found->state, selected, d["writable"].toBool()));
        record["driveStatus"] = driveStatus(id);
        append(record, id, d["label"].toString(), selected);
    }
    auto folders = m_catalog.folders();
    if (folderVault() && !folders.contains(m_selected.root)) folders.insert(m_selected.root, m_selectedKey);
    for (auto it = folders.cbegin(); it != folders.cend(); ++it) {
        const auto id = folderId(it.key());
        const bool selected = folderVault() && m_selected.root == it.key();
        const auto found = m_inventory.constFind(id);
        const bool present = found != m_inventory.cend() && found->key == it.value();
        const auto status = selected ? currentVault()["status"].toString()
            : present ? vaultStatus(found->state, false, found->writable)
            : m_scanningDrives ? QStringLiteral("unknown") : QStringLiteral("offline");
        auto record = vaultRecord(it.value(), status);
        record["folder"] = it.key();
        record["remembered"] = m_catalog.folders().contains(it.key());
        append(record, id, QFileInfo(it.key()).fileName(), selected);
    }
    for (const auto &saved : m_catalog.entries()) {
        const auto key = saved.toMap()["key"].toString();
        if (!seen.contains(key)) append(vaultRecord(key, "offline"), {}, {}, false);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const QVariant &left, const QVariant &right) {
        const auto a = left.toMap(), b = right.toMap();
        if (a["pinned"] != b["pinned"]) return a["pinned"].toBool();
        const bool aOffline = a["status"] == "offline", bOffline = b["status"] == "offline";
        if (aOffline != bOffline) return !aOffline;
        const auto ga = a["group"].toString(), gb = b["group"].toString();
        if (ga.isEmpty() != gb.isEmpty()) return gb.isEmpty();
        const int order = ga.compare(gb, Qt::CaseInsensitive);
        return order ? order < 0 : a["name"].toString().compare(b["name"].toString(), Qt::CaseInsensitive) < 0;
    });
    return rows;
}

bool Backend::labelVault(const QString &key, const QString &name, const QString &group, bool pinned) {
    if (key.isEmpty() || !acceptsActions()) return false;
    for (const auto &row : vaults()) {
        if (row.toMap()["key"] != key) continue;
        if (!m_catalog.save(key, name, group, pinned)) return false;
        emit changed();
        return true;
    }
    return false;
}

QString Backend::driveStatus(const QString &id) const {
    const auto found = m_driveRecords.constFind(id);
    if (found != m_driveRecords.cend()) return found->status;
    return m_scanningDrives ? QStringLiteral("checking") : QStringLiteral("inaccessible");
}

bool Backend::canPairDrive() const {
    if (m_scanningDrives || !external() || !m_connected || !known() || mounted() || !acceptsActions() || m_compute.busy()) return false;
    const auto record = m_driveRecords.value(selectedId());
    return record.status == "unfamiliar" || (record.status == "unpaired" && record.writable && m_writable);
}

bool Backend::canForgetDrive() const {
    return !m_scanningDrives && external() && m_connected && known() && !mounted() && acceptsActions() && !m_compute.busy()
        && driveStatus(selectedId()) == "paired";
}

void Backend::pairDrive(const QString &id, const QString &status, const QString &revision) {
    changeDrive(id, status, revision, true);
}

void Backend::forgetDrive(const QString &id, const QString &revision) {
    changeDrive(id, QStringLiteral("paired"), revision, false);
}

void Backend::changeDrive(const QString &id, const QString &status, const QString &revision, bool pair) {
    if (!acceptsActions() || m_closing) return;
    const auto record = m_driveRecords.value(id);
    if (id.isEmpty() || id != selectedId() || revision != driveRevision()
        || record.status != status || record.root.root != m_selected.root
        || !(pair ? canPairDrive() : canForgetDrive()) || !present() || !record.root.current()) {
        refresh();
        m_driveNotice = tr("The drive selection changed. Review the drive again.");
        emit changed();
        return;
    }
    // Keep removable-media reads and the durable write off the UI thread.
    // The worker receives a pinned root and the exact identity reviewed.
    launch(pair ? PairDrive : ForgetDrive, [record, pair, catalog=m_catalog, tools=m_tools] {
        const auto view = Storage::view(tools);
        if (!view.known || view.open() || !record.root.current()) return false;
        auto probe = DriveIdentity::inspect(record.root);
        const auto before = catalog.drivePins();
        if (!before.available || (pair && before.full())) return false;
        if (record.status == "unpaired") {
            if (!pair || probe.state != DriveIdentity::State::Missing) return false;
            probe = DriveIdentity::create(record.root);
        } else if (probe.fingerprint != record.fingerprint) {
            return false;
        }
        if (probe.state != DriveIdentity::State::Present || probe.fingerprint.size() != 32
            || before.keys.contains(probe.fingerprint) == pair || !record.root.current()) return false;
        if (!catalog.setDrivePaired(probe.fingerprint, pair)) return false;
        const auto after = catalog.drivePins();
        const auto readback = DriveIdentity::inspect(record.root);
        return after.available && after.keys.contains(probe.fingerprint) == pair
            && readback.state == DriveIdentity::State::Present && readback.fingerprint == probe.fingerprint;
    });
}
