#pragma once

// Keeps the copper areas of an open board filled. After each edit it finds out in the background what is out of date and fills
// that again, while the document goes on with the copper of before. The work is done on a copy of the design; when the design
// has changed again before it is ready, it is stopped, and what it found is thrown away.

#include "board/Check.h"
#include "board/Filling.h"

#include <QObject>

#include <future>

namespace bl::board {

class BoardDocument;

class CopperFill : public QObject {
    Q_OBJECT
public:
    enum class Mode {
        WhenAsked, // for scripts: nothing happens by itself
        Look,      // after an edit it is found out what is out of date, and no more
        Fill       // and that is filled again
    };
    enum class State { NotFilled, OutOfDate, Filled };

    explicit CopperFill(BoardDocument& document);
    ~CopperFill() override; // stops what is running in the background, and waits until it has: that is never long

    void setMode(Mode mode);
    Mode mode() const { return m_mode; }

    void fill();     // all that is not filled or out of date, at once
    void fillSoon(); // the same in the background
    void look();     // finds out at once what is out of date
    bool isBusy() const { return m_job.valid() || m_due; } // something is found out or filled in the background, or about to be

    // As far as it is known: call look() first, or listen to changed(), for how it is after an edit.
    State stateOf(const QUuid& area) const;
    bool isKnown() const;                                // it is, for the design as it is now
    const Filling* fillingOf(const QUuid& area) const;   // the last one, as long as it can stand for the area; null: none
    bool isReady() const;                                // everything is filled, and known to be

    // For what is written into files. Nothing that is out of date goes into one: with Mode::Fill the areas are filled first,
    // otherwise the design comes without the copper that is out of date.
    Design forFile();
    Design forRecovery() const; // for a copy that must not wait: with what is known to be as it should
    // The same for files that make no sense without the copper, as those for the factory: why they cannot be written now.
    // Empty when they can.
    QString whyNotReady();

    // What is open when only copper counts that is known to be as it should: for answers somebody relies on.
    std::vector<OpenLine> provenOpen();

signals:
    void changed(); // other copper, or something else is out of date

private:
    friend class BoardDocument;
    struct Result {
        quint64 revision = 0;
        bool fills = false;
        bool done = false, failed = false;
        Fillings fresh;
        QSet<QUuid> current; // of those the design had
    };
    void designChanged(); // by the document, after each change
    void startSoon();
    void start();
    void finish(int number);
    void take(Result result);
    void now(bool fills);
    void stop();
    static Result work(Filler& filler, const Design& design, quint64 revision, bool fills, const std::atomic_bool* stop, unsigned threads);
    using Fed = QHash<QUuid, std::shared_ptr<const Filling>>; // what somebody has been told last
    template <class T> void feed(T& to, Fed& fed) const;
    void feed(Continuity& to) const;
    void feed(Check& to) const;

    BoardDocument& m_document;
    Mode m_mode = Mode::WhenAsked;
    bool m_due = false, m_asked = false; // to be started; somebody wants it filled whatever the mode is
    Filler m_filler;                     // while m_job is valid it belongs to that
    std::atomic_bool m_stop = false;
    std::future<Result> m_job;
    int m_number = 0; // of that
    std::optional<quint64> m_known; // the revision that is known
    QSet<QUuid> m_current;
    mutable Fed m_fedToContinuity, m_fedToCheck;
};

} // namespace bl::board
