#include "library/tabledelegates/defaultdelegate.h"

#include <QApplication>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>

#include "library/basetracktablemodel.h"
#include "library/columncache.h"
#include "moc_defaultdelegate.cpp"
#include "track/keyutils.h"
#include "util/painterscope.h"
#include "widget/wtracktableview.h"

namespace {

mixxx::track::io::key::ChromaticKey parseKeyFromDisplayText(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return mixxx::track::io::key::INVALID;
    }

    auto key = KeyUtils::guessKeyFromText(trimmed);
    if (key == mixxx::track::io::key::INVALID) {
        // Handle compound formats like "8A (Am)", "1m (Am)", or "F♯/G♭"
        const int spaceIdx = trimmed.indexOf(QLatin1Char(' '));
        if (spaceIdx > 0) {
            key = KeyUtils::guessKeyFromText(trimmed.left(spaceIdx));
        }
        if (key == mixxx::track::io::key::INVALID) {
            const int slashIdx = trimmed.indexOf(QLatin1Char('/'));
            if (slashIdx > 0) {
                key = KeyUtils::guessKeyFromText(trimmed.left(slashIdx));
            }
        }
    }

    return key;
}

mixxx::track::io::key::ChromaticKey resolveRowKey(
        const QModelIndex& index,
        const QString& displayText) {
    // Prefer exact numeric ChromaticKey from BaseTrackTableModel::COLUMN_LIBRARYTABLE_KEY_ID
    // so harmonic highlighting works across every notation (Custom, Camelot/Lancelot, OpenKey, Traditional)
    // with zero display-text cache staleness.
    if (const auto* pTrackModel = qobject_cast<const BaseTrackTableModel*>(index.model())) {
        const int keyIdCol = pTrackModel->fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_KEY_ID);
        if (keyIdCol >= 0) {
            const QVariant keyIdVar = index.sibling(index.row(), keyIdCol).data();
            bool ok = false;
            const int keyId = keyIdVar.toInt(&ok);
            if (ok) {
                const auto numericKey = KeyUtils::keyFromNumericValue(keyId);
                if (numericKey != mixxx::track::io::key::INVALID) {
                    return numericKey;
                }
            }
        }
    }
    return parseKeyFromDisplayText(displayText);
}

} // namespace

DefaultDelegate::DefaultDelegate(QTableView* pTableView)
        : QStyledItemDelegate(pTableView),
          m_pTrackTableView(qobject_cast<WTrackTableView*>(pTableView)) {
}

void DefaultDelegate::paint(
        QPainter* painter,
        const QStyleOptionViewItem& option,
        const QModelIndex& index) const {
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);

    if (m_pTrackTableView &&
            index.column() == m_pTrackTableView->keyColumn() &&
            m_pTrackTableView->activeDeckKey() != mixxx::track::io::key::INVALID &&
            !opt.text.isEmpty()) {
        const auto rowKey = resolveRowKey(index, opt.text);
        if (m_pTrackTableView->isKeyCompatibleWithActiveDeck(rowKey)) {
            PainterScope painterScope(painter);
            const QWidget* pWidget = opt.widget ? opt.widget : m_pTrackTableView;
            QStyle* pStyle = pWidget ? pWidget->style() : QApplication::style();

            // Paint standard item background (selection / hover / alternating row) without text
            if (pStyle) {
                QStyleOptionViewItem bgOpt = opt;
                bgOpt.text.clear();
                bgOpt.icon = QIcon();
                pStyle->drawControl(QStyle::CE_ItemViewItem, &bgOpt, painter, pWidget);
            }

            const bool isSelected = (opt.state & QStyle::State_Selected) != 0;
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setRenderHint(QPainter::TextAntialiasing, true);

            // Subtle Rekordbox 7 green (#2FD96B) harmonic-match key badge
            const QRectF badgeRect = QRectF(opt.rect).adjusted(2.5, 2.5, -2.5, -2.5);
            if (badgeRect.width() > 6.0 && badgeRect.height() > 6.0) {
                QPainterPath badgePath;
                badgePath.addRoundedRect(badgeRect, 3.0, 3.0);
                painter->fillPath(
                        badgePath,
                        QColor(0x2F, 0xD9, 0x6B, isSelected ? 52 : 32));
                painter->setPen(QPen(
                        QColor(0x2F, 0xD9, 0x6B, isSelected ? 165 : 110),
                        1.0));
                painter->drawPath(badgePath);
            }

            // Bright Rekordbox 7 harmonic-compatible key green (#2FD96B)
            QFont keyFont = opt.font;
            keyFont.setBold(true);
            painter->setFont(keyFont);
            painter->setPen(isSelected ? QColor(0x4A, 0xE5, 0x82) : QColor(0x2F, 0xD9, 0x6B));

            QRect textRect = pStyle
                    ? pStyle->subElementRect(QStyle::SE_ItemViewItemText, &opt, pWidget)
                    : opt.rect.adjusted(5, 0, -5, 0);
            if (!textRect.isValid() || textRect.width() <= 0) {
                textRect = opt.rect.adjusted(5, 0, -5, 0);
            }
            const QFontMetrics fm(keyFont);
            const QString elidedText = fm.elidedText(opt.text, Qt::ElideRight, textRect.width());
            painter->drawText(
                    textRect,
                    static_cast<int>(opt.displayAlignment) | Qt::AlignVCenter,
                    elidedText);
            return;
        }
    }

    if (opt.state & QStyle::State_Selected) {
        setHighlightedTextColor(opt, index);
    }
    // TODO Guarantee font/bg contrast with ALL track colors

    QStyledItemDelegate::paint(painter, opt, index);
}

void DefaultDelegate::setHighlightedTextColor(
        QStyleOptionViewItem& option,
        const QModelIndex& index) const {
    // Get the palette's selected text color
    QColor hlColor = option.palette.highlightedText().color();
    //  Get the 'played' or 'missing' color from the model.
    auto colorData = index.data(Qt::ForegroundRole);
    if (colorData.canConvert<QColor>()) {
        const QColor fgColor = colorData.value<QColor>();
        if (fgColor == hlColor) {
            return;
        }
        // Blend the colors 50/50
        hlColor = QColor(
                static_cast<int>((fgColor.red() + hlColor.red()) / 2),
                static_cast<int>((fgColor.green() + hlColor.green()) / 2),
                static_cast<int>((fgColor.blue() + hlColor.blue()) / 2));
        option.palette.setColor(QPalette::Normal, QPalette::HighlightedText, hlColor);
        option.palette.setColor(QPalette::Inactive, QPalette::HighlightedText, hlColor);
    }
}
