// Launchpad's arranging & folder management: cross-page drag, drag-to-merge folders, drag out of
// custom folders, inline folder rename, and remove/restore (shell/launchpad_order.h).
#include "ui/launchpad.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "notice.h"
#include "shell/desktop_shortcut.h"
#include "shell/drop_target.h"
#include "shell/launchpad_categories.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <unordered_map>

namespace atrium {

namespace {

// Rest before neighbours slide aside: long enough that crossing a cell's rim on the way to its icon
// (to make or fill a folder) does not push that icon away first.
constexpr double kRestMs = 260;
constexpr float kGlideRate = 16; // the tiles' approach to their places, per second
constexpr float kLiftScale = 1.12f;
constexpr float kLabelH = design::kTypeFootnoteLine, kLabelGap = design::kSpaceS; // as launchpad.cpp's tiles
// Over an icon (its square, not its cell) a drop goes into it; once lit, the zone widens so the hand's
// tremor does not drop it again.
constexpr float kMergeZone = 0.6f, kMergeHold = 0.8f;

void EraseFolderApp(std::vector<LaunchpadFolder>& folders, std::vector<std::wstring>& order, std::wstring_view folderId, std::wstring_view appId)
{
    for (size_t fi = 0; fi < folders.size(); ++fi) {
        if (!SameLaunchpadId(folders[fi].id, folderId))
            continue;
        std::erase_if(folders[fi].apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); });
        if (folderId.starts_with(L'#')) // a built-in folder stays, whatever is left in it
            return;
        if (folders[fi].apps.size() == 1) {
            const std::wstring survivor = folders[fi].apps.front();
            auto at = std::ranges::find_if(order, [&](const std::wstring& id) { return SameLaunchpadId(id, folderId); });
            if (at != order.end())
                *at = survivor;
            else
                order.push_back(survivor);
            folders.erase(folders.begin() + ptrdiff_t(fi));
        } else if (folders[fi].apps.empty()) {
            std::erase_if(order, [&](const std::wstring& id) { return SameLaunchpadId(id, folderId); });
            folders.erase(folders.begin() + ptrdiff_t(fi));
        }
        return;
    }
}

void RemoveAppFromFolderList(std::vector<LaunchpadFolder>& folders, std::vector<std::wstring>& order, std::wstring_view appId)
{
    for (size_t fi = folders.size(); fi-- > 0;) {
        if (std::ranges::any_of(folders[fi].apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); })) {
            const std::wstring fid = folders[fi].id;
            EraseFolderApp(folders, order, fid, appId);
        }
    }
}

bool AppInFolderList(const std::vector<LaunchpadFolder>& folders, std::wstring_view appId)
{
    return std::ranges::any_of(
        folders, [&](const LaunchpadFolder& f) { return std::ranges::any_of(f.apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); }); });
}

void CommitMerge(std::vector<LaunchpadFolder>& folders, std::vector<std::wstring>& order, const std::wstring& newFolderId, const std::wstring& movedId,
                 const std::wstring& targetId, bool targetIsCustomFolder, std::wstring& openedFolderId)
{
    std::erase(order, movedId);
    for (LaunchpadFolder& f : folders) {
        if (f.id == targetId && targetIsCustomFolder) {
            if (std::ranges::find(f.apps, movedId) == f.apps.end())
                f.apps.push_back(movedId);
            openedFolderId = f.id;
            return;
        }
    }
    LaunchpadFolder created{newFolderId, Tr(L"New folder"), {targetId, movedId}};
    openedFolderId = created.id;
    folders.push_back(std::move(created));
    auto at = std::ranges::find(order, targetId);
    if (at != order.end())
        *at = openedFolderId;
    else
        order.push_back(openedFolderId);
}

} // namespace

void Launchpad::ApplyOrder()
{
    const auto& order = ActiveOrder();
    if (order.empty())
        return;
    std::unordered_map<std::wstring, size_t> rank;
    for (size_t i = 0; i < order.size(); ++i)
        rank.try_emplace(NormalizeLaunchpadId(order[i]), i);
    // Those the user placed, as placed; new ones after them, as they came.
    std::ranges::stable_sort(tiles_, {}, [&](const CatalogApp& a) {
        const auto it = rank.find(NormalizeLaunchpadId(a.id));
        return it == rank.end() ? order.size() : it->second;
    });
}

std::vector<int> Launchpad::DragOrder() const
{
    const auto* folder = dragInFolder_ ? FolderApps(dragFolderId_) : nullptr;
    const std::vector<CatalogApp>& source = folder ? *folder : tiles_;
    const bool sameList = dragInFolder_ == liftedFromFolder_;
    const int n = int(source.size());
    const int itemCount = std::max(0, n - (sameList && lifted_ >= 0 && lifted_ < n ? 1 : 0));
    std::vector<int> out;
    out.reserve(size_t(itemCount) + 1);
    for (int i = 0; i < n; ++i)
        if (!sameList || i != lifted_)
            out.push_back(i);
    const int hole = std::clamp(dragInsert_, 0, int(out.size()));
    out.insert(out.begin() + hole, -1);
    return out;
}

void Launchpad::Lift()
{
    const auto& source = Shown();
    if (!down_ || dragging_ || pressed_ < 0 || !Arranging() || pressed_ >= int(source.size()))
        return;
    lifted_ = pressed_;
    liftedFromFolder_ = dragInFolder_ = IsArrangeableFolder(openFolder_);
    dragFolderId_ = openFolder_;
    liftedApp_ = source[size_t(lifted_)];
    liftedId_ = liftedApp_.id;
    dragInsert_ = lifted_;
    dragPendingSlot_ = mergeTarget_ = -1;
    dragEdge_ = 0;
    catDragHover_ = -1;
    pressed_ = hover_ = -1;
    hoverHit_ = kGlass;
    searchField_.ClearHover();
    POINT p{};
    GetCursorPos(&p);
    p = surface_.ScreenToContent(p);
    liftAt_ = D2D1::Point2F(float(p.x) / surface_.Scale(), float(p.y) / surface_.Scale());
    SetTimer(surface_.Hwnd(), kDragTimer, 50, nullptr);
    surface_.Invalidate();
}

void Launchpad::MoveLifted(POINT pt)
{
    const float s = surface_.Scale();
    liftAt_ = D2D1::Point2F(float(pt.x) / s, float(pt.y) / s);
    UpdateDragTarget();
    surface_.Invalidate();
}

bool Launchpad::UpdateCategoryDragHover()
{
    catDragHover_ = -1;
    if (liftedId_.starts_with(L'#') || !Query().empty() || !openFolder_.empty())
        return false;
    const auto it = std::ranges::find_if(catDragPills_, [&](const CatPillHit& pill) {
        const bool inside = liftAt_.x >= pill.rect.left && liftAt_.x < pill.rect.right && liftAt_.y >= pill.rect.top && liftAt_.y < pill.rect.bottom;
        return inside && pill.catIndex >= 0 && pill.catIndex < int(layout_.categories.size()) &&
               layout_.categories[size_t(pill.catIndex)].id != activeCategory_;
    });
    if (it == catDragPills_.end())
        return false;
    catDragHover_ = it->catIndex;
    mergeTarget_ = -1;
    dragPendingSlot_ = -1;
    dragEdge_ = 0;
    return true;
}

void Launchpad::UpdateDragEdge(double now)
{
    const bool inCatBar = Query().empty() && openFolder_.empty() && liftAt_.y >= catBarRect_.top && liftAt_.y < catBarRect_.bottom;
    const float leftEdge = std::max(kDragEdgeMargin, grid_.gridLeft - 4.f);
    const float rightEdge = std::min(w_ - kDragEdgeMargin, grid_.gridLeft + float(grid_.cols) * grid_.cellW + 4.f);
    int edge = inCatBar ? 0 : (liftAt_.x < leftEdge ? -1 : liftAt_.x > rightEdge ? 1 : 0);
    if ((edge < 0 && page_ <= 0) || (edge > 0 && page_ + 1 >= Pages()))
        edge = 0;
    if (edge != dragEdge_) {
        dragEdge_ = edge;
        dragEdgeMs_ = now;
    }
}

void Launchpad::UpdateDragTarget()
{
    const double now = ClockMs();
    if (dragInFolder_) {
        const float gridRight = grid_.gridLeft + float(grid_.cols) * grid_.cellW;
        const float gridBottom = grid_.gridTop + float(grid_.rows) * grid_.cellH;
        const bool out = liftAt_.x < grid_.gridLeft - 24 || liftAt_.x > gridRight + 24 || liftAt_.y < grid_.gridTop - 24 || liftAt_.y > gridBottom + 24;
        if (out) {
            dragInFolder_ = false;
            openFolder_.clear();
            auto it = std::ranges::find(tiles_, dragFolderId_, &CatalogApp::id);
            const int idx = it != tiles_.end() ? int(it - tiles_.begin()) : int(tiles_.size()) - 1;
            page_ = std::clamp(idx / std::max(1, grid_.perPage), 0, std::max(0, Pages() - 1));
            pageShown_ = float(page_);
            pageSpeed_ = 0;
            dragInsert_ = int(tiles_.size());
            dragPendingSlot_ = mergeTarget_ = -1;
            dragEdge_ = 0;
        }
    }
    if (UpdateCategoryDragHover())
        return;
    const std::vector<int> order = DragOrder();
    const int itemCount = std::max(0, int(order.size()) - 1);
    const int col = std::clamp(int(std::floor((liftAt_.x - grid_.gridLeft) / grid_.cellW)), 0, grid_.cols - 1);
    const int row = std::clamp(int(std::floor((liftAt_.y - grid_.gridTop) / grid_.cellH)), 0, grid_.rows - 1);
    const int slot = page_ * grid_.perPage + row * grid_.cols + col;
    const float cx = grid_.gridLeft + float(col) * grid_.cellW + grid_.cellW * 0.5f;
    const float cy = grid_.gridTop + float(row) * grid_.cellH + grid_.cellH * 0.5f;
    const float iconY = cy - (hideLabels_ ? 0.f : (kLabelGap + kLabelH) / 2); // the icon sits above its name
    const int occupant = slot >= 0 && slot < int(order.size()) ? order[size_t(slot)] : -1;
    const float zone = grid_.iconDip * (occupant >= 0 && occupant == mergeTarget_ ? kMergeHold : kMergeZone);
    const bool overIcon = std::fabs(liftAt_.x - cx) < zone && std::fabs(liftAt_.y - iconY) < zone;
    const bool carriesFolder = FolderApps(liftedId_) != nullptr;
    const bool selfFolder = liftedFromFolder_ && !dragInFolder_ && occupant >= 0 && tiles_[size_t(occupant)].id == dragFolderId_;
    const bool canMerge = !dragInFolder_ && !carriesFolder && overIcon && occupant >= 0 && !selfFolder;
    mergeTarget_ = canMerge ? occupant : -1;
    if (canMerge) {
        dragPendingSlot_ = -1;
    } else {
        const int target = std::min(std::max(0, slot), itemCount);
        if (target == dragInsert_) {
            dragPendingSlot_ = -1;
        } else if (target != dragPendingSlot_) {
            dragPendingSlot_ = target;
            dragPendingMs_ = now;
        }
    }
    UpdateDragEdge(now);
}

void Launchpad::DragTick()
{
    if (lifted_ < 0)
        return;
    const double now = ClockMs();
    bool changed = false;
    if (dragPendingSlot_ >= 0 && now - dragPendingMs_ >= kRestMs) {
        dragInsert_ = dragPendingSlot_;
        dragPendingSlot_ = -1;
        changed = true;
    }
    if (dragEdge_ != 0) {
        if (now - dragEdgeMs_ >= kDragEdgeMs) {
            dragEdgeMs_ = now;
            const int next = std::clamp(page_ + dragEdge_, 0, Pages() - 1);
            if (next != page_) {
                SetPage(next);
                UpdateDragTarget();
            }
        }
        changed = true;
    }
    if (changed)
        surface_.Invalidate();
}

void Launchpad::DropIntoCategory(int catTarget, const std::wstring& movedId)
{
    if (catTarget < 0 || catTarget >= int(layout_.categories.size()))
        return;
    std::vector<std::wstring> movedIds;
    if (IsCustomFolder(movedId)) {
        if (const auto* folderApps = FolderApps(movedId))
            for (const CatalogApp& a : *folderApps)
                if (!a.id.empty() && !a.id.starts_with(L'#'))
                    movedIds.push_back(a.id);
    } else {
        movedIds.push_back(movedId);
    }
    const std::wstring targetCatId = layout_.categories[size_t(catTarget)].id;
    auto sameId = [](const std::wstring& target) { return [&](const std::wstring& s) { return SameLaunchpadId(s, target); }; };
    {
        LaunchpadCategory& dst = layout_.categories[size_t(catTarget)];
        for (const std::wstring& id : movedIds) {
            std::erase_if(dst.excluded, sameId(id));
            if (std::ranges::none_of(dst.pinned, sameId(id)))
                dst.pinned.push_back(id);
            if (std::ranges::none_of(dst.order, sameId(id)) && !AppInFolderList(dst.folders, id))
                dst.order.push_back(id);
        }
    }
    if (LaunchpadCategory* src = ActiveCategoryMutable(); src && src->id != targetCatId) {
        if (IsCustomFolder(movedId)) {
            std::erase_if(src->folders, [&](const LaunchpadFolder& f) { return f.id == movedId; });
            std::erase_if(src->order, sameId(movedId));
        }
        for (const std::wstring& id : movedIds) {
            std::erase_if(src->pinned, sameId(id));
            if (!IsCustomFolder(movedId))
                RemoveAppFromFolderList(src->folders, src->order, id);
            std::erase_if(src->order, sameId(id));
            if (!src->preset.empty()) {
                const auto it = std::ranges::find_if(apps_, [&](const CatalogApp& app) { return SameLaunchpadId(app.id, id); });
                if (it != apps_.end() && ClassifyLaunchpadPreset(*it, StartFolderFor(id)) == src->preset && std::ranges::none_of(src->excluded, sameId(id)))
                    src->excluded.push_back(id);
            }
        }
    }
    SaveLayout(true); // Clamp() replaces layout_.categories, so keep only targetCatId across this boundary.
    Split();
    if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
        openFolder_.clear();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    pageSpeed_ = 0;
    Log(L"launchpad: moved %s into category %s", movedId.c_str(), targetCatId.c_str());
}

void Launchpad::MergeDroppedTile(int mergeIdx, bool fromFolder, const std::wstring& folderId, const std::wstring& movedId)
{
    const std::wstring targetId = tiles_[size_t(mergeIdx)].id;
    if (fromFolder && targetId == folderId)
        return;
    const bool targetIsFolder = IsArrangeableFolder(targetId);
    if (IsBuiltInFolder(targetId))
        BuiltInFolderEntry(targetId);
    if (fromFolder && IsBuiltInFolder(folderId))
        BuiltInFolderEntry(folderId);
    std::vector<std::wstring>& activeOrder = ActiveOrder();
    std::vector<LaunchpadFolder>& activeFolders = ActiveFolders();
    if (activeOrder.empty())
        for (const CatalogApp& a : tiles_)
            activeOrder.push_back(a.id);
    if (fromFolder)
        EraseFolderApp(activeFolders, activeOrder, folderId, movedId);
    std::wstring createdOrTarget;
    CommitMerge(activeFolders, activeOrder, layout_.NewFolderId(), movedId, targetId, targetIsFolder, createdOrTarget);
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    if (!targetIsFolder && !createdOrTarget.empty()) {
        ShowFolder(createdOrTarget);
        StartFolderNaming();
        editField_.Reset();
    }
    Log(L"launchpad: merged %s into %s", movedId.c_str(), createdOrTarget.c_str());
}

LaunchpadFolder& Launchpad::BuiltInFolderEntry(const std::wstring& id)
{
    std::vector<LaunchpadFolder>& folders = ActiveFolders();
    for (LaunchpadFolder& f : folders)
        if (f.id == id)
            return f;
    LaunchpadFolder entry{id, L"", {}};
    if (const auto* shown = FolderApps(id))
        for (const CatalogApp& a : *shown)
            entry.apps.push_back(a.id);
    folders.push_back(std::move(entry));
    return folders.back();
}

void Launchpad::DropIntoActiveFolder(const std::vector<int>& order, const std::wstring& folderId, const std::wstring& movedId, D2D1_POINT_2F dropAt)
{
    if (IsBuiltInFolder(folderId))
        BuiltInFolderEntry(folderId);
    for (LaunchpadFolder& f : ActiveFolders()) {
        if (f.id != folderId)
            continue;
        const auto* cur = FolderApps(folderId);
        if (!cur)
            break;
        std::vector<std::wstring> next;
        next.reserve(order.size());
        for (int idx : order)
            next.push_back(idx < 0 ? movedId : (*cur)[size_t(idx)].id);
        f.apps = std::move(next);
        break;
    }
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    tilePos_[movedId] = dropAt;
}

void Launchpad::DropIntoRootOrder(const std::vector<int>& order, bool fromFolder, const std::wstring& folderId, const std::wstring& movedId,
                                  D2D1_POINT_2F dropAt)
{
    std::wstring survivorId;
    if (fromFolder && IsBuiltInFolder(folderId))
        BuiltInFolderEntry(folderId);
    if (fromFolder && IsCustomFolder(folderId)) {
        for (const LaunchpadFolder& f : ActiveFolders())
            if (f.id == folderId && f.apps.size() == 2)
                survivorId = f.apps[0] == movedId ? f.apps[1] : f.apps[0];
    }
    std::vector<std::wstring> nextOrder;
    nextOrder.reserve(order.size());
    for (int idx : order) {
        std::wstring itemId = idx < 0 ? movedId : tiles_[size_t(idx)].id;
        if (fromFolder && !survivorId.empty() && itemId == folderId)
            itemId = survivorId;
        nextOrder.push_back(std::move(itemId));
    }
    if (fromFolder)
        EraseFolderApp(ActiveFolders(), ActiveOrder(), folderId, movedId);
    ActiveOrder() = std::move(nextOrder);
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    tilePos_[movedId] = dropAt;
    Log(L"launchpad: arranged (%zu root tiles)", ActiveOrder().size());
}

void Launchpad::CancelDrag()
{
    KillTimer(surface_.Hwnd(), kDragTimer);
    if (lifted_ >= 0) {
        lifted_ = -1;
        liftedFromFolder_ = dragInFolder_ = false;
        dragFolderId_.clear();
        liftedId_.clear();
        liftedApp_ = {};
        mergeTarget_ = dragPendingSlot_ = -1;
        dragEdge_ = 0;
        catDragHover_ = -1;
    }
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    if (stale_ && !closing_) {
        stale_ = false;
        Refresh();
    } else {
        surface_.Invalidate();
    }
}

void Launchpad::DropLifted()
{
    KillTimer(surface_.Hwnd(), kDragTimer);
    if (lifted_ < 0)
        return;
    const std::vector<int> order = DragOrder();
    const int mergeIdx = mergeTarget_;
    const int catTarget = catDragHover_;
    const bool inFolder = dragInFolder_, fromFolder = liftedFromFolder_;
    const std::wstring movedId = liftedId_, folderId = dragFolderId_;
    const D2D1_POINT_2F dropAt{liftAt_.x - grid_.cellW / 2 + float(page_) * w_, liftAt_.y - grid_.cellH / 2};
    lifted_ = -1;
    liftedFromFolder_ = dragInFolder_ = false;
    mergeTarget_ = dragPendingSlot_ = -1;
    dragEdge_ = 0;
    catDragHover_ = -1;

    if (catTarget >= 0 && catTarget < int(layout_.categories.size()) && !movedId.starts_with(L'#'))
        DropIntoCategory(catTarget, movedId);
    else if (mergeIdx >= 0 && mergeIdx < int(tiles_.size()))
        MergeDroppedTile(mergeIdx, fromFolder, folderId, movedId);
    else if (inFolder)
        DropIntoActiveFolder(order, folderId, movedId, dropAt);
    else
        DropIntoRootOrder(order, fromFolder, folderId, movedId, dropAt);
    if (stale_) {
        stale_ = false;
        Refresh();
    } else {
        UpdatePageTargets(true);
        surface_.Invalidate();
    }
}

void Launchpad::HideApp(const CatalogApp& app)
{
    const std::wstring appId = app.id;
    const std::wstring appName = app.name;
    if (Hidden(appId))
        return;
    const auto customIt = std::ranges::find_if(layout_.customApps, [&](const LaunchpadCustomApp& c) { return SameLaunchpadId(c.path, appId); });
    const bool isCustom = customIt != layout_.customApps.end();
    if (layout_.order.empty() && activeCategory_ == kAllCategoryId && !isCustom)
        for (const CatalogApp& t : tiles_)
            layout_.order.push_back(t.id);
    const auto sameId = [&](const std::wstring& id) { return SameLaunchpadId(id, appId); };
    RemoveAppFromFolderList(layout_.folders, layout_.order, appId);
    std::erase_if(layout_.order, sameId);
    for (LaunchpadCategory& cat : layout_.categories) {
        RemoveAppFromFolderList(cat.folders, cat.order, appId);
        std::erase_if(cat.order, sameId);
        std::erase_if(cat.pinned, sameId);
        std::erase_if(cat.excluded, sameId);
    }
    const bool catalogMatch =
        std::ranges::any_of(catalog_.Apps(), [&](const CatalogApp& a) { return AppCatalog::IsLaunchable(a) && SameLaunchpadId(a.id, appId); });
    if (isCustom)
        layout_.customApps.erase(customIt);
    if (!isCustom || catalogMatch)
        layout_.hidden.push_back(appId);
    if (isCustom)
        apps_ = LaunchableApps();
    SaveLayout(false);
    Split();
    if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
        openFolder_.clear();
    if (!Query().empty())
        Filter();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    UpdatePageTargets(true);
    surface_.Invalidate();
    Log(L"launchpad: %s removed", appName.c_str());
}

void Launchpad::RestoreApp(std::wstring id)
{
    std::erase_if(layout_.hidden, [&](const std::wstring& hiddenId) { return SameLaunchpadId(hiddenId, id); });
    SaveLayout(false);
    Split();
    if (!Query().empty())
        Filter();
    UpdatePageTargets(true);
    surface_.Invalidate();
    Log(L"launchpad: restored %s", id.c_str());
}

void Launchpad::RestoreAllHidden()
{
    if (layout_.hidden.empty())
        return;
    layout_.hidden.clear();
    SaveLayout(false);
    Split();
    if (!Query().empty())
        Filter();
    UpdatePageTargets(true);
    surface_.Invalidate();
    Log(L"launchpad: restored all removed apps");
}

void Launchpad::RemoveAppFromFolder(const std::wstring& folderId, std::wstring appId)
{
    if (!IsCustomFolder(folderId))
        return;
    std::vector<std::wstring>& activeOrder = ActiveOrder();
    if (activeOrder.empty())
        for (const CatalogApp& t : tiles_)
            activeOrder.push_back(t.id);
    EraseFolderApp(ActiveFolders(), activeOrder, folderId, appId);
    const bool folderEmpty = std::ranges::none_of(ActiveFolders(), [&](const LaunchpadFolder& f) { return f.id == folderId && !f.apps.empty(); });
    auto at = std::ranges::find(activeOrder, folderId);
    if (at != activeOrder.end())
        activeOrder.insert(at + 1, std::move(appId));
    else if (std::ranges::find(activeOrder, appId) == activeOrder.end())
        activeOrder.push_back(std::move(appId));
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    if (folderEmpty)
        openFolder_.clear();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    UpdatePageTargets(true);
    surface_.Invalidate();
}

void Launchpad::UngroupFolder(const std::wstring& folderId)
{
    if (!IsCustomFolder(folderId))
        return;
    std::vector<std::wstring>& activeOrder = ActiveOrder();
    std::vector<LaunchpadFolder>& activeFolders = ActiveFolders();
    if (activeOrder.empty())
        for (const CatalogApp& t : tiles_)
            activeOrder.push_back(t.id);
    std::vector<std::wstring> freed;
    for (size_t i = 0; i < activeFolders.size(); ++i) {
        if (activeFolders[i].id != folderId)
            continue;
        freed = std::move(activeFolders[i].apps);
        activeFolders.erase(activeFolders.begin() + ptrdiff_t(i));
        break;
    }
    auto at = std::ranges::find(activeOrder, folderId);
    if (at != activeOrder.end()) {
        at = activeOrder.erase(at);
        activeOrder.insert(at, freed.begin(), freed.end());
    } else {
        activeOrder.insert(activeOrder.end(), freed.begin(), freed.end());
    }
    Log(L"launchpad: folder %s ungrouped", folderId.c_str());
    if (openFolder_ == folderId) {
        openFolder_.clear();
        if (inlineEdit_ == InlineEdit::Folder) {
            inlineEdit_ = InlineEdit::None;
            editField_.SetFocused(false);
            editField_.Reset();
        }
    }
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    UpdatePageTargets(true);
    surface_.Invalidate();
}

void Launchpad::StartFolderNaming()
{
    if (!IsCustomFolder(openFolder_) || !Query().empty())
        return;
    inlineEdit_ = InlineEdit::Folder;
    editCatId_.clear();
    searchField_.SetFocused(false);
    editField_.SetPlaceholder(Tr(L"New folder"), false);
    editField_.Reset(FolderTitle(openFolder_));
    editField_.SetFocused(true);
    surface_.Invalidate();
    editField_.PlaceIme();
}

void Launchpad::FinishFolderNaming(bool commit) { FinishInlineEdit(commit); }

// The tile's place on the sheet glides to its cell's; drawn where it is now on this page.
D2D1_RECT_F Launchpad::Glide(const std::wstring& id, D2D1_RECT_F cell, int page, float dx)
{
    const D2D1_POINT_2F goal = D2D1::Point2F(cell.left + float(page) * w_, cell.top);
    auto [it, added] = tilePos_.try_emplace(id, goal);
    D2D1_POINT_2F& p = it->second;
    if (!added && (std::abs(p.x - goal.x) > 0.3f || std::abs(p.y - goal.y) > 0.3f)) {
        p.x = motion::Approach(p.x, goal.x, glideMs_, kGlideRate);
        p.y = motion::Approach(p.y, goal.y, glideMs_, kGlideRate);
        gliding_ = true;
    } else {
        p = goal;
    }
    const float x = p.x - float(page) * w_ + dx;
    return D2D1::RectF(x, p.y, x + (cell.right - cell.left), p.y + (cell.bottom - cell.top));
}

void Launchpad::PaintLifted(Canvas& c, const Theme& t)
{
    if (lifted_ < 0 || !Arranging())
        return;
    const float w = grid_.cellW, h = grid_.cellH;
    const D2D1_RECT_F cell = D2D1::RectF(liftAt_.x - w / 2, liftAt_.y - h / 2, liftAt_.x + w / 2, liftAt_.y + h / 2);
    c.BeginGroup(0.92f, kLiftScale, liftAt_.x, liftAt_.y);
    PaintTile(c, t, liftedApp_, -1, cell);
    c.EndGroup();
    tilePos_.erase(liftedId_);
}

// Desktop shortcuts dragged in from Explorer (the desktop's .lnk files). The thread's OLE apartment is
// initialized by the host; the drop target shares drop_target's data extraction.

struct LaunchpadDropTarget : winrt::implements<LaunchpadDropTarget, IDropTarget> {
    Launchpad& owner;
    bool hasFiles = false;

    explicit LaunchpadDropTarget(Launchpad& launchpad) : owner(launchpad) {}

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD /*keyState*/, POINTL pt, DWORD* effect) noexcept override
    {
        if (!effect)
            return E_INVALIDARG;
        hasFiles = drop_target::HasFileDropData(data);
        *effect = hasFiles ? owner.ExternalDragEnter(data, *effect, POINT{pt.x, pt.y}) : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD /*keyState*/, POINTL pt, DWORD* effect) noexcept override
    {
        if (!effect)
            return E_INVALIDARG;
        *effect = hasFiles ? owner.ExternalDragOver(*effect, POINT{pt.x, pt.y}) : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() noexcept override
    {
        hasFiles = false;
        owner.ExternalDragLeave();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD /*keyState*/, POINTL pt, DWORD* effect) noexcept override
    {
        if (!effect)
            return E_INVALIDARG;
        const bool hadFiles = hasFiles || drop_target::HasFileDropData(data);
        hasFiles = false;
        *effect = hadFiles && data ? owner.ExternalDrop(data, *effect, POINT{pt.x, pt.y}) : DROPEFFECT_NONE;
        return S_OK;
    }
};

void Launchpad::RegisterDropTarget()
{
    if (!surface_.Hwnd() || dropTarget_)
        return;
    winrt::com_ptr<LaunchpadDropTarget> target = winrt::make_self<LaunchpadDropTarget>(*this);
    const HRESULT hr = RegisterDragDrop(surface_.Hwnd(), target.get());
    if (SUCCEEDED(hr)) {
        dropTarget_ = target;
        Log(L"launchpad: RegisterDragDrop succeeded (hwnd %p)", static_cast<void*>(surface_.Hwnd()));
        return;
    }
    Log(L"launchpad: RegisterDragDrop failed (0x%08lX)", static_cast<unsigned long>(hr));
}

void Launchpad::UnregisterDropTarget()
{
    if (dropTarget_ && surface_.Hwnd() && IsWindow(surface_.Hwnd()))
        RevokeDragDrop(surface_.Hwnd());
    dropTarget_ = nullptr;
}

void Launchpad::EnsureLayoutLoaded()
{
    if (layoutLoaded_)
        return;
    layout_ = LoadLaunchpadLayout();
    layoutLoaded_ = true;
    if (!layout_.categoriesInitialized)
        layout_.categories = DefaultLaunchpadCategories();
    activeCategory_ = kAllCategoryId;
    BuildStartFolderMap();
    apps_ = LaunchableApps();
    Split();
}

bool Launchpad::AddImportedShortcuts(const std::vector<desktop_shortcut::ShortcutInfo>& shortcuts, int insertAt)
{
    if (shortcuts.empty())
        return true;
    EnsureLayoutLoaded();
    size_t missing = 0;
    for (const desktop_shortcut::ShortcutInfo& info : shortcuts) {
        const bool alreadyCustom = std::ranges::any_of(layout_.customApps, [&](const LaunchpadCustomApp& c) { return SameLaunchpadId(c.path, info.target); });
        if (!alreadyCustom)
            ++missing;
    }
    if (layout_.customApps.size() + missing > 256)
        return false;
    std::vector<std::wstring>& order = ActiveOrder();
    if (order.empty())
        for (const CatalogApp& t : tiles_)
            order.push_back(t.id);
    if (insertAt < 0)
        insertAt = int(order.size());
    insertAt = std::clamp(insertAt, 0, int(order.size()));
    for (const desktop_shortcut::ShortcutInfo& info : shortcuts) {
        const LaunchpadCustomApp custom = LaunchpadCustomAppFromShortcut(info);
        const std::wstring appId = custom.path;
        const auto sameId = [&](const std::wstring& existing) { return SameLaunchpadId(existing, appId); };
        std::erase_if(layout_.hidden, sameId);
        const bool alreadyCustom = std::ranges::any_of(layout_.customApps, [&](const LaunchpadCustomApp& c) { return SameLaunchpadId(c.path, appId); });
        if (!alreadyCustom)
            layout_.customApps.push_back(custom);
        if (LaunchpadCategory* cat = ActiveCategoryMutable()) {
            std::erase_if(cat->excluded, sameId);
            if (std::ranges::none_of(cat->pinned, sameId))
                cat->pinned.push_back(appId);
        }
        order.insert(order.begin() + insertAt, appId);
        ++insertAt;
    }
    SaveLayout(activeCategory_ != kAllCategoryId);
    apps_ = LaunchableApps();
    Split();
    if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
        openFolder_.clear();
    if (!Query().empty())
        Filter();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    pageSpeed_ = 0;
    UpdatePageTargets(true);
    if (surface_.Visible())
        surface_.Invalidate();
    Log(L"launchpad: imported %zu desktop shortcut(s)", shortcuts.size());
    return true;
}

desktop_shortcut::ShortcutDropKind Launchpad::PreviewShortcutFilesDrop(const std::vector<std::wstring>& paths)
{
    EnsureLayoutLoaded();
    const desktop_shortcut::DesktopDirs dirs = desktop_shortcut::CurrentDesktopDirectories();
    const desktop_shortcut::ShortcutDropPlan plan =
        desktop_shortcut::PlanDesktopShortcutPaths(paths, dirs, [this](const std::wstring& key) { return TargetPresentInLaunchpad(key); });
    if (plan.kind == desktop_shortcut::ShortcutDropKind::None) {
        Log(L"launchpad: bar drop rejected %s (reason %d)", plan.rejectedPath.c_str(), int(plan.rejection));
        return desktop_shortcut::ShortcutDropKind::None;
    }
    if (plan.newCount > 0 && layout_.customApps.size() + plan.newCount > 256) {
        Log(L"launchpad: bar drop refused (Launchpad full)");
        return desktop_shortcut::ShortcutDropKind::None;
    }
    return plan.kind;
}

bool Launchpad::ImportShortcutFilesFromBar(const std::vector<std::wstring>& paths)
{
    EnsureLayoutLoaded();
    const desktop_shortcut::DesktopDirs dirs = desktop_shortcut::CurrentDesktopDirectories();
    const desktop_shortcut::ShortcutDropOutcome outcome = desktop_shortcut::RunDesktopShortcutPaths(
        paths, dirs, [this](const std::wstring& key) { return TargetPresentInLaunchpad(key); },
        [this](size_t newCount) { return layout_.customApps.size() + newCount <= 256; },
        [this](const std::vector<desktop_shortcut::ShortcutInfo>& added) { return AddImportedShortcuts(added, -1); });
    if (!outcome.succeeded) {
        Log(L"launchpad: bar drop failed %s (reason %d)", outcome.rejectedPath.c_str(), int(outcome.rejection));
        return false;
    }
    const bool addedAny = outcome.plan.kind == desktop_shortcut::ShortcutDropKind::Add;
    if (!PostLaunchpadShortcutNotice(addedAny, outcome.undoToken))
        Log(L"launchpad: shortcut notice could not be posted");
    Log(L"launchpad: bar entry drop: %zu shortcut(s), %zu added", outcome.plan.items.size(), outcome.plan.newCount);
    return true;
}

void Launchpad::ConfirmImportDesktopShortcuts(POINT screen)
{
    if (!menu)
        return;
    menuOpen_ = true;
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    surface_.Invalidate();
    constexpr int kImport = 1;
    constexpr int kImportAndHide = 2;
    // The bar's destructive-action confirmation (an app's Force close): a header question, then the act or Cancel.
    std::vector<MenuEntry> entries = {
        {Tr(L"Import desktop shortcuts?"), 0, false, false, true},
        {},
        {Tr(L"Move to the Recycle Bin"), kImport},
        {Tr(L"Move and hide system icons"), kImportAndHide},
        {Tr(L"Cancel"), 0},
    };
    menu->Open(
        std::move(entries), screen, MenuPlace::Below,
        [this](int cmd) {
            if (cmd == kImport)
                ImportDesktopShortcuts(false);
            else if (cmd == kImportAndHide)
                ImportDesktopShortcuts(true);
        },
        [this] { MenuClosed(); });
}

void Launchpad::ImportDesktopShortcuts(bool hideSystemIcons)
{
    EnsureLayoutLoaded();
    const desktop_shortcut::DesktopDirs dirs = desktop_shortcut::CurrentDesktopDirectories();
    desktop_shortcut::ShortcutImportOptions options;
    options.hideSystemIcons = hideSystemIcons;
    const desktop_shortcut::ShortcutImportOutcome outcome = desktop_shortcut::RunDesktopShortcutImport(
        dirs, [this](const std::wstring& key) { return TargetPresentInLaunchpad(key); },
        [this](size_t newCount) { return layout_.customApps.size() + newCount <= 256; },
        [this](const std::vector<desktop_shortcut::ShortcutInfo>& added) { return AddImportedShortcuts(added, -1); }, options);
    Log(L"launchpad: desktop import scanned %zu, added %zu, already %zu, skipped %zu, moved %zu, hidden system icons %zu, already hidden %zu", outcome.scanned,
        outcome.added, outcome.existing, outcome.skipped, outcome.moved.size(), outcome.hiddenSystemIcons, outcome.alreadyHiddenSystemIcons);
    std::optional<size_t> hiddenSystemIcons;
    if (outcome.systemIconsRequested)
        hiddenSystemIcons = outcome.hiddenSystemIcons;
    if (!PostLaunchpadImportNotice(outcome.added, outcome.existing, outcome.skipped, outcome.undoToken, hiddenSystemIcons, outcome.alreadyHiddenSystemIcons))
        Log(L"launchpad: desktop import notice could not be posted");
    // The panel closes so the notice card is not held back by it; the undo lives on the card.
    Close(false);
}

bool Launchpad::CanAcceptExternalDrop() const
{
    return surface_.Visible() && !closing_ && Query().empty() && openFolder_.empty() && !Picking() && !DialogOpen() && !menuOpen_ && lifted_ < 0;
}

int Launchpad::GridSlotAt(POINT screenPt) const
{
    if (grid_.cols <= 0 || grid_.rows <= 0 || grid_.cellW <= 0.f || grid_.cellH <= 0.f)
        return -1;
    const float s = surface_.Scale();
    const POINT content = surface_.ScreenToContent(screenPt);
    const float x = float(content.x) / s, y = float(content.y) / s;
    const float gridW = float(grid_.cols) * grid_.cellW, gridH = float(grid_.rows) * grid_.cellH;
    if (x < grid_.gridLeft || x >= grid_.gridLeft + gridW || y < grid_.gridTop || y >= grid_.gridTop + gridH)
        return -1;
    const int col = std::clamp(int((x - grid_.gridLeft) / grid_.cellW), 0, grid_.cols - 1);
    const int row = std::clamp(int((y - grid_.gridTop) / grid_.cellH), 0, grid_.rows - 1);
    return row * grid_.cols + col;
}

D2D1_RECT_F Launchpad::CellRingRect(int slot) const
{
    const D2D1_RECT_F cell = Cell(slot);
    const float cx = (cell.left + cell.right) / 2;
    const float icon = grid_.iconDip;
    const float block = hideLabels_ ? icon : icon + kLabelGap + kLabelH;
    const float top = cell.top + (cell.bottom - cell.top - block) / 2;
    constexpr float kPad = 5.f;
    return D2D1::RectF(cx - icon / 2 - kPad, top - kPad, cx + icon / 2 + kPad, top + icon + kPad);
}

std::wstring Launchpad::ItemTargetKey(const CatalogApp& app) const
{
    if (!app.target.empty())
        return desktop_shortcut::TargetKey(app.target);
    if (!desktop_shortcut::LooksLikeFilesystemPath(app.id))
        return {};
    if (desktop_shortcut::HasLnkExtension(app.id)) {
        desktop_shortcut::ShortcutInfo info;
        if (!desktop_shortcut::ParseShortcutFile(app.id, info))
            return {};
        return desktop_shortcut::TargetKey(info.target);
    }
    return desktop_shortcut::TargetKey(app.id);
}

bool Launchpad::TargetPresentInLaunchpad(std::wstring_view key) const
{
    if (key.empty())
        return false;
    for (const CatalogApp& app : apps_) {
        if (Hidden(app.id))
            continue;
        if (ItemTargetKey(app) == key)
            return true;
    }
    return false;
}

int Launchpad::ExistingTileIndex(std::wstring_view key) const
{
    if (key.empty())
        return -1;
    for (size_t i = 0; i < tiles_.size(); ++i) {
        if (Hidden(tiles_[i].id))
            continue;
        if (ItemTargetKey(tiles_[i]) == key)
            return int(i);
    }
    return -1;
}

DWORD Launchpad::ExternalDropEffect(DWORD allowed) const
{
    const desktop_shortcut::ShortcutDropKind kind = externalDrop_.plan.kind;
    if (externalDrop_.plan.items.empty() || kind == desktop_shortcut::ShortcutDropKind::None)
        return DROPEFFECT_NONE;
    DWORD mask = allowed & (DROPEFFECT_COPY | DROPEFFECT_LINK);
    if (mask == 0)
        mask = externalAllowed_;
    const bool merge = kind == desktop_shortcut::ShortcutDropKind::Merge;
    const DWORD preferred = merge ? DROPEFFECT_LINK : DROPEFFECT_COPY;
    const DWORD fallback = merge ? DROPEFFECT_COPY : DROPEFFECT_LINK;
    if (mask & preferred)
        return preferred;
    if (mask & fallback)
        return fallback;
    return DROPEFFECT_NONE;
}

void Launchpad::UpdateExternalDrop(POINT screenPt)
{
    externalDrop_.page = -1;
    externalDrop_.ring = {};
    externalDrop_.insert = 0;
    if (externalDrop_.plan.items.empty() || externalDrop_.plan.kind == desktop_shortcut::ShortcutDropKind::None || grid_.perPage <= 0)
        return;
    const int slot = GridSlotAt(screenPt);
    externalDrop_.insert = ComputeLaunchpadDropIndex(page_, grid_.perPage, slot, int(tiles_.size()));
    const int pageStart = page_ * grid_.perPage;
    int ringSlot = std::clamp(externalDrop_.insert - pageStart, 0, grid_.perPage - 1);
    externalDrop_.page = page_;
    if (externalDrop_.plan.kind == desktop_shortcut::ShortcutDropKind::Merge) {
        const int existing = ExistingTileIndex(externalDrop_.plan.items.front().targetKey);
        if (existing >= 0) {
            externalDrop_.page = existing / grid_.perPage;
            ringSlot = existing % grid_.perPage;
        }
    }
    externalDrop_.ring = CellRingRect(ringSlot);
}

void Launchpad::ClearExternalDrop(bool invalidate)
{
    const bool active = externalDrop_.plan.kind != desktop_shortcut::ShortcutDropKind::None || !externalDrop_.plan.items.empty();
    externalDrop_ = {};
    externalAllowed_ = 0;
    if (invalidate && active && surface_.Hwnd())
        surface_.Invalidate();
}

DWORD Launchpad::ExternalDragEnter(IDataObject* data, DWORD allowed, POINT screenPt)
{
    ClearExternalDrop(false);
    if (!CanAcceptExternalDrop()) {
        Log(L"launchpad: drop ignored (not taking shortcuts in this view)");
        return DROPEFFECT_NONE;
    }
    if (!data || !drop_target::HasFileDropData(data)) {
        Log(L"launchpad: drop ignored (no shell file data)");
        return DROPEFFECT_NONE;
    }
    const desktop_shortcut::DesktopDirs dirs = desktop_shortcut::CurrentDesktopDirectories();
    desktop_shortcut::ShortcutDropPlan plan =
        desktop_shortcut::PlanDesktopShortcutDrop(data, dirs, [this](const std::wstring& key) { return TargetPresentInLaunchpad(key); });
    if (plan.kind == desktop_shortcut::ShortcutDropKind::None) {
        Log(L"launchpad: rejected drop %s (reason %d)", plan.rejectedPath.c_str(), int(plan.rejection));
        return DROPEFFECT_NONE;
    }
    externalAllowed_ = allowed & (DROPEFFECT_COPY | DROPEFFECT_LINK);
    externalDrop_.plan = std::move(plan);
    UpdateExternalDrop(screenPt);
    const desktop_shortcut::ShortcutInfo& first = externalDrop_.plan.items.front().shortcut;
    Log(L"launchpad: drop enter %s -> %s (%s)", first.path.c_str(), first.target.c_str(),
        externalDrop_.plan.kind == desktop_shortcut::ShortcutDropKind::Add ? L"add" : L"exists");
    surface_.Invalidate();
    return ExternalDropEffect(allowed);
}

DWORD Launchpad::ExternalDragOver(DWORD allowed, POINT screenPt)
{
    if (externalDrop_.plan.items.empty() || externalDrop_.plan.kind == desktop_shortcut::ShortcutDropKind::None || !CanAcceptExternalDrop()) {
        ClearExternalDrop();
        return DROPEFFECT_NONE;
    }
    UpdateExternalDrop(screenPt);
    surface_.Invalidate();
    return ExternalDropEffect(allowed);
}

void Launchpad::ExternalDragLeave() { ClearExternalDrop(); }

DWORD Launchpad::ExternalDrop(IDataObject* data, DWORD allowed, POINT screenPt)
{
    if (!CanAcceptExternalDrop() || !data) {
        ClearExternalDrop();
        return DROPEFFECT_NONE;
    }
    if (externalAllowed_ == 0)
        externalAllowed_ = allowed & (DROPEFFECT_COPY | DROPEFFECT_LINK);
    const desktop_shortcut::DesktopDirs dirs = desktop_shortcut::CurrentDesktopDirectories();
    const int slot = GridSlotAt(screenPt);
    const int insertAt = ComputeLaunchpadDropIndex(page_, grid_.perPage, slot, int(tiles_.size()));
    const desktop_shortcut::ShortcutDropOutcome outcome = desktop_shortcut::RunDesktopShortcutDrop(
        data, dirs, [this](const std::wstring& key) { return TargetPresentInLaunchpad(key); },
        [this](size_t newCount) { return layout_.customApps.size() + newCount <= 256; },
        [this, insertAt](const std::vector<desktop_shortcut::ShortcutInfo>& added) { return AddImportedShortcuts(added, insertAt); });
    if (!outcome.succeeded) {
        Log(L"launchpad: rejected drop %s (reason %d)", outcome.rejectedPath.c_str(), int(outcome.rejection));
        ClearExternalDrop();
        return DROPEFFECT_NONE;
    }
    const bool addedAny = outcome.plan.kind == desktop_shortcut::ShortcutDropKind::Add;
    const DWORD preferred = addedAny ? DROPEFFECT_COPY : DROPEFFECT_LINK;
    const DWORD fallback = addedAny ? DROPEFFECT_LINK : DROPEFFECT_COPY;
    DWORD effect = DROPEFFECT_NONE;
    if (externalAllowed_ & preferred)
        effect = preferred;
    else if (externalAllowed_ & fallback)
        effect = fallback;
    if (!PostLaunchpadShortcutNotice(addedAny, outcome.undoToken))
        Log(L"launchpad: shortcut notice could not be posted");
    outsideClosePending_ = false;
    if (surface_.Hwnd())
        KillTimer(surface_.Hwnd(), kOutsideCloseTimer);
    const size_t accepted = outcome.plan.items.size();
    const size_t added = outcome.plan.newCount;
    ClearExternalDrop(false);
    surface_.Invalidate();
    Log(L"launchpad: dropped %zu shortcut(s): %zu added to Launchpad, %zu already there", accepted, added, accepted - added);
    return effect;
}

void Launchpad::PaintExternalDrop(Canvas& c, const Theme& t, int page, float dx)
{
    const desktop_shortcut::ShortcutDropKind kind = externalDrop_.plan.kind;
    if (kind == desktop_shortcut::ShortcutDropKind::None || externalDrop_.page != page || externalDrop_.ring.right <= externalDrop_.ring.left)
        return;
    const D2D1_RECT_F ring = D2D1::RectF(externalDrop_.ring.left + dx, externalDrop_.ring.top, externalDrop_.ring.right + dx, externalDrop_.ring.bottom);
    const float radius = grid_.iconDip * 0.24f + 5.f;
    if (kind == desktop_shortcut::ShortcutDropKind::Add) {
        kit::DropTarget(c, t, ring, radius, 1.f);
        return;
    }
    c.Fill(ring, radius, kit::Alpha(t.text, 0.08f));
    c.StrokeDashed(ring, radius, kit::Alpha(t.text, 0.82f), 2.f, 6.f, 4.f);
}

} // namespace atrium
