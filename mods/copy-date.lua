-- name: Copy date
-- author: wincpp
-- description: puts today's date on the clipboard, and answers "date" in the search card
-- permissions: clipboard

command("Copy date", function()
    copy(today())
end)

search(function(q)
    if q == "date" then
        return { title = today(), subtitle = "Enter copies today's date", copy = today() }
    end
end)

hotkey("Win+Shift+D", function()
    copy(today())
end)
