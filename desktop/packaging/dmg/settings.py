# Finder coordinates are in points, measured from the top-left of the content.
files = [defines["app"]]
symlinks = {"Applications": "/Applications"}
format = "UDZO"
filesystem = "HFS+"
background = defines["background"]
# Finder can retain a user's path/status bars, so leave room below the labels.
window_rect = ((180, 180), (620, 366))
icon_locations = {"Aurora.app": (155, 175), "Applications": (465, 175)}
icon_size = 128
text_size = 14
default_view = "icon-view"
arrange_by = None
show_toolbar = False
show_status_bar = False
show_pathbar = False
show_sidebar = False
show_tab_view = False
