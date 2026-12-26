// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include "StaticPasteboard.h"
#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/PagePasteboardContext.h>
#include <WebCore/Pasteboard.h>
#include <algorithm>
#include <cstdio>
#include <wtf/MainThread.h>

namespace {

namespace wc = WebCore;
using board = wc::Pasteboard;
using owner = wc::local_pasteboard;
constexpr auto origin = "https://one.test"_s;
constexpr auto other_origin = "https://two.test"_s;
constexpr auto plain = "text/plain"_s;
constexpr auto custom = "application/x-selection"_s;

struct text_reader final : wc::PasteboardWebContentReader {
    bool readPlainText(const String& value) final
    {
        ++calls;
        text = value;
        return true;
    }
    unsigned calls { 0 };
    String text;
};

struct file_reader final : wc::PasteboardFileReader {
    void readFilename(const String&) final { ++calls; }
    void readBuffer(const String&, const String&, Ref<wc::SharedBuffer>&&) final { ++calls; }
    unsigned calls { 0 };
};

bool check_editor_text()
{
    auto document = owner::create(std::nullopt, origin);
    auto writer = document->open();
    auto reader = document->open();
    auto text = String::fromUTF8("字🙂\nsecond line");
    wc::PasteboardWebContent selection;
    selection.contentOrigin = origin;
    selection.canSmartCopyOrDelete = true;
    selection.text = text;
    writer->write(selection);
    if (!reader->hasData() || reader->isStatic() || reader->changeCount() != 1 || !reader->canSmartReplace()
        || reader->readOrigin() != origin || reader->readString(0, plain) != text || !reader->readString(1, plain).isNull())
        return false;
    auto items = reader->allPasteboardItemInfo();
    auto bytes = reader->readBuffer(0, plain);
    if (!items || items->size() != 1 || items->first().webSafeTypesByFidelity != Vector<String> { plain }
        || reader->pasteboardItemInfo(1) || !bytes || String::fromUTF8(bytes->span()) != text)
        return false;
    wc::PasteboardPlainText entry;
    reader->read(entry);
    if (entry.text != text)
        return false;
    reader->read(entry, wc::PlainTextURLReadingPolicy::AllowURL, 1);
    text_reader sink;
    reader->read(sink, wc::WebContentReadingPolicy::OnlyRichTextTypes);
    reader->read(sink);
    file_reader files;
    reader->read(files);
    return entry.text.isNull() && sink.calls == 1 && sink.text == text && sink.contentOrigin() == origin
        && !files.calls && reader->fileContentState() == board::FileContentState::NoFileOrImageData;
}

bool check_staged_transfer()
{
    auto document = owner::create(std::nullopt, origin);
    auto writer = document->open();
    auto reader = document->open();
    wc::StaticPasteboard stage;
    stage.writeString(plain, "visible"_s);
    stage.writeStringInCustomData(custom, "same-origin"_s);
    if (!stage.isStatic() || !stage.hasNonDefaultData() || writer->hasData())
        return false;
    auto item = stage.takeCustomData();
    item.setOrigin(origin);
    writer->writeCustomData({ item });
    if (stage.hasData() || reader->typesSafeForBindings(origin) != Vector<String> { plain, custom }
        || !reader->typesSafeForBindings(other_origin).isEmpty() || reader->typesForLegacyUnsafeBindings() != Vector<String> { plain }
        || !reader->readString(custom).isNull() || reader->readStringInCustomData(custom) != "same-origin"_s)
        return false;
    auto revision = reader->changeCount();
    item.writeString(plain, "replacement"_s);
    writer->writeCustomData({ item, item });
    item.setOrigin(other_origin);
    writer->writeCustomData({ item });
    if (reader->changeCount() != revision || reader->readString(plain) != "visible"_s)
        return false;
    writer->clear(custom);
    if (reader->readString(plain) != "visible"_s || !reader->readStringInCustomData(custom).isNull())
        return false;
    writer->clear();
    return !reader->hasData() && reader->readOrigin().isNull() && reader->changeCount() == revision + 2;
}

bool check_isolation()
{
    auto first = owner::create(std::nullopt, origin);
    auto second = owner::create(std::nullopt, origin);
    auto first_handle = first->open();
    first_handle->writePlainText("first"_s, board::CannotSmartReplace);
    if (!first->matches(std::nullopt, origin) || first->matches(std::nullopt, other_origin)
        || first->matches(wc::PageIdentifier { 17 }, origin) || second->open()->hasData())
        return false;
    auto a = board::createForCopyAndPaste({ });
    auto b = board::createForCopyAndPaste({ });
    auto c = board::createForCopyAndPaste(wc::PagePasteboardContext::create());
    a->writePlainText("isolated"_s, board::CannotSmartReplace);
    if (a->readString(plain) != "isolated"_s || b->hasData() || c->hasData() || first_handle->readString(plain) != "first"_s)
        return false;
    std::unique_ptr<board> old_handle;
    {
        auto old_document = owner::create(wc::PageIdentifier { 17 }, origin);
        old_handle = old_document->open();
        old_handle->writePlainText("expired"_s, board::CannotSmartReplace);
        if (!old_handle->hasData())
            return false;
    }
    old_handle->writePlainText("late"_s, board::CannotSmartReplace);
    auto new_document = owner::create(wc::PageIdentifier { 17 }, origin);
    return !old_handle->hasData() && old_handle->readString(plain).isNull()
        && !old_handle->allPasteboardItemInfo() && !new_document->open()->hasData();
}

bool check_limits_and_urls()
{
    auto document = owner::create(std::nullopt, origin);
    auto handle = document->open();
    std::span<char16_t> units;
    auto oversized = String::createUninitialized(owner::maximum_code_units + 1, units);
    std::fill(units.begin(), units.end(), u'文');
    auto full = oversized.left(owner::maximum_code_units);
    handle->writePlainText(full, board::CanSmartReplace);
    auto revision = handle->changeCount();
    handle->writePlainText(oversized, board::CannotSmartReplace);
    handle->writeString("text/html"_s, "x"_s);
    if (!revision || handle->changeCount() != revision || handle->readString(plain) != full || !handle->canSmartReplace())
        return false;
    handle->clear();
    handle->writeString("text/uri-list"_s, "file:///local"_s);
    handle->writeString("text/uri-list"_s, "https://user@one.test/private"_s);
    if (handle->hasData())
        return false;
    constexpr auto link = "https://one.test/selection"_s;
    handle->writeString("text/uri-list"_s, link);
    wc::PasteboardPlainText text;
    handle->read(text, wc::PlainTextURLReadingPolicy::IgnoreURL);
    if (!text.text.isNull())
        return false;
    handle->read(text);
    String title;
    return text.text == link && handle->readURL(0, title).string() == link && !handle->readURL(1, title).isValid();
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread())
        return 3;
    if (!check_editor_text())
        return 4;
    if (!check_staged_transfer())
        return 5;
    if (!check_isolation())
        return 6;
    if (!check_limits_and_urls())
        return 7;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_LOCAL_PASTEBOARD_PASS");
    return result;
}
