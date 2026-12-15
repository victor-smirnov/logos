// The schemas demo's client (IDL version 2): structured data both ways between
// C++ and a Logos library in another process.
//
// Every argument and result here is a schema document. The client builds one
// with the generated view class (`lib::Book::make(doc)`, then `set_*`), the call
// copies it into the command's document, and a reply is read through the same
// classes (`b.title()`, `b.published().year()`). Values are derived by hand in
// the comments.
//
//   client PORT
#include "library.hpp"
#include "show.hpp"
#include "transport.hpp"

#include <logos/reactor/reactor.hpp>
#include <logos/reactor/scheduler.hpp>

#include <cstdio>
#include <cstdlib>
#include <print>

using namespace logos::hrpc;
using namespace demo_hrpc;
using logos::idl::Seq;
using logos::writ::WritCtr;

namespace {

struct NewBook {
    std::string_view title;
    std::initializer_list<std::string_view> authors;
    int64_t year, month;
    std::optional<std::string_view> isbn;
    int64_t copies;
    std::optional<std::string_view> subtitle;
};

// A `Book` document in `doc`. Fields at their default are not set, so they are
// not written: `month` 1 and `copies` 1 read back as the default.
lib::Book make_book(WritCtr& doc, const NewBook& n) {
    auto b = lib::Book::make(doc).value();
    (void)b.set_title(n.title);
    auto a = Seq<std::string_view>::make(doc).value();
    for (auto s : n.authors) (void)a.push_back(s);
    (void)b.set_authors(a);
    auto d = lib::Date::make(doc).value();
    (void)d.set_year(n.year);
    if (n.month != 1) (void)d.set_month(n.month);
    (void)b.set_published(d);
    if (n.isbn) (void)b.set_isbn(n.isbn);
    if (n.copies != 1) (void)b.set_copies(n.copies);
    if (n.subtitle) (void)b.set_subtitle(n.subtitle);
    return b;
}

void print_book(const lib::Book& b) {
    std::println("  title         {}", b.title());
    std::println("  subtitle      {}", show::opt(b.subtitle()));
    std::println("  authors       {}", show::strs(b.authors()));
    std::println("  published     {}-{:02}", b.published().year(), b.published().month());
    std::println("  isbn          {}", show::opt(b.isbn()));
    std::println("  copies        {}", b.copies());
    std::println("  on the wire   keys {}", show::keys(b));
}

int run(Session& session) {
    HrpcChannel ch(session);
    auto boot = session.call(kBootstrap, Request::make().value());
    if (!boot || !boot->is_ok()) { std::println("bootstrap failed"); return 1; }
    lib::Library lib(ch, id_of(Bytes::read(boot->result(), boot->doc.holder())));

    // The client's own document: the arguments it builds live here until a call
    // copies them into its command.
    auto own = WritCtr::make(4096).value();

    const NewBook books[] = {
        {"Dune", {"Frank Herbert"}, 1965, 8, "978-0441013593", 3, std::nullopt},
        {"Good Omens", {"Terry Pratchett", "Neil Gaiman"}, 1990, 5, std::nullopt, 1,
         "The Nice and Accurate Prophecies of Agnes Nutter, Witch"},
        {"Small Gods", {"Terry Pratchett"}, 1992, 1, std::nullopt, 2, std::nullopt},
        {"Neverwhere", {"Neil Gaiman"}, 1996, 9, std::nullopt, 1, std::nullopt},
    };
    std::string ids;
    for (auto& n : books) ids += (ids.empty() ? "" : " ") + std::to_string(**lib.add(make_book(own, n)));
    std::println("add             ids {}", ids);                                   // 0 1 2 3

    // A nested schema, a sequence, Options, defaults, read back. Good Omens has
    // no ISBN and one copy (the default), so neither is on the wire: keys 0
    // title, 1 authors, 2 published, 6 subtitle.
    auto g = lib.get(1);
    std::println("get 1");
    print_book(***g);
    auto none = lib.get(9);
    std::println("get 9           {}", **none ? "found" : "none");

    // A query is a schema whose every field may be left out; `limit` defaults to 10.
    auto q = lib::Query::make(own).value();
    (void)q.set_author(std::string_view("Terry Pratchett"));
    std::println("search author   {}", show::titles(**lib.search(q)));            // Good Omens, Small Gods
    q = lib::Query::make(own).value();
    (void)q.set_from_year(int64_t(1991));
    (void)q.set_limit(1);
    std::println("search 1991+ 1  {}", show::titles(**lib.search(q)));            // Small Gods (1992): one of two
    q = lib::Query::make(own).value();
    (void)q.set_title_has(std::string_view("ever"));
    std::println("search 'ever'   {}", show::titles(**lib.search(q)));            // Neverwhere

    // A string-keyed map in the reply: books per author.
    auto s = lib.stats();
    const auto by = (*s)->by_author();
    std::println("stats           {} books, {} copies; Pratchett {}, Gaiman {}, Herbert {}",   // 4, 3+1+2+1 = 7
                 (*s)->books(), (*s)->copies(), by.get("Terry Pratchett").value_or(0),
                 by.get("Neil Gaiman").value_or(0), by.get("Frank Herbert").value_or(0));

    // A document is read as a schema only if it carries the schema's code and
    // every required field (title, authors, published). One with a title alone
    // is not a Book.
    auto partial = lib::Book::make(own).value();
    (void)partial.set_title(std::string_view("Untitled draft"));
    const logos::writ::Object po(partial.idl_map_.to_anyval(), partial.idl_map_.holder());
    std::println("view partial    {}", lib::Book::view(po) ? "a Book" : "not a Book (a required field is missing)");
    std::println("round trips     {}", ch.round_trips());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s PORT\n", argv[0]); return 2; }
    const uint16_t port = uint16_t(std::atoi(argv[1]));
    int rc = 1;
    logos::reactor::Reactor reactor;
    reactor.spawn([&]() {
        auto sock = logos::reactor::TcpSocket::connect_to("127.0.0.1", port);
        if (!sock) { std::println("client: cannot connect to {}", port); return; }
        Session session(std::move(*sock), SessionSide::Client);
        logos::reactor::Scheduler::current()->spawn([&session]() { session.run(); }, "reader");
        if (!session.start()) { std::println("client: session refused"); return; }
        rc = run(session);
        session.close();
    }, "client");
    reactor.run();
    return rc;
}
