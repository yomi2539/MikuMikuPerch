#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace MikuMikuPerch
{
    // A Google Calendar read through its secret address in iCal format (Settings → the
    // calendar → "Secret address in iCal format"). Read only: nothing is ever written to the
    // calendar. The address works like a password, so it is kept in this user's platform credential storage
    // (Windows DPAPI or the desktop Secret Service on Linux), only ever sent to calendar.google.com over HTTPS, and never written to logs.
    struct CalendarEvent
    {
        std::wstring title;
        std::int64_t start=0,end=0;   // seconds since 1970; an all-day event starts at local midnight
        bool allDay=false;
        std::wstring key;             // the event and its start: told about once
    };

    // Whether text is such an address (https://calendar.google.com/calendar/ical/.../*.ics).
    // Returns an explanation when it is not (empty when fine).
    std::wstring CheckCalendarAddress(const std::wstring& address);

    // The events of an iCal file between from and to, soonest first, repeating ones (RRULE:
    // daily, weekly, monthly, yearly) expanded, moved and cancelled ones taken into account.
    // Times with a time zone are taken as this computer's local time.
    std::vector<CalendarEvent> ReadCalendar(const std::string& ics,std::int64_t from,std::int64_t to);

    // An opaque value safe to store in the settings file.
    std::wstring ProtectText(const std::wstring& text);
    std::wstring UnprotectText(const std::wstring& stored);

}
