#pragma once

#include <string>
#include <vector>

#include <wx/dialog.h>

#include "libslic3r/TextureMapping.hpp"

class wxDataViewListCtrl;
class wxBitmapButton;
class wxBoxSizer;
class wxDataViewEvent;

namespace Slic3r {
namespace GUI {

// The "My filaments" library: the user's filaments with colour, TD and in-stock flag. Kept inside one hidden user
// filament preset ("~ My filament library", in its notes) so it syncs through Orca Cloud with the other presets, with a
// local copy in the config folder as a fallback.
std::vector<FilamentLibraryEntry> load_filament_library();
bool                              save_filament_library(const std::vector<FilamentLibraryEntry> &entries);
// Name of the hidden preset, so preset lists can leave it out.
const std::string &filament_library_preset_name();
// Write the library's colour -> TD map into the project (filament_transmission_distances), merged with what the
// project already had (the library wins). Returns true when the project value changed.
bool sync_filament_library_to_project();
// TD of a physical filament slot (1-based) from the project's colour -> TD map; 0 when unknown.
float filament_library_slot_td(unsigned int physical_filament_id);

class FilamentLibraryDialog : public wxDialog
{
public:
    explicit FilamentLibraryDialog(wxWindow *parent);

private:
    void rebuild_list();
    void rebuild_slot_buttons();
    int  selected_row() const;
    bool edit_entry(FilamentLibraryEntry &entry, const wxString &title);
    void persist();

    void on_add();
    void on_edit();
    void on_delete();
    void on_add_from_slots();
    void on_use_in_slot(size_t slot);
    void on_suggest();
    void on_value_changed(wxDataViewEvent &evt);

    std::vector<FilamentLibraryEntry> m_entries;
    wxDataViewListCtrl               *m_list { nullptr };
    wxBoxSizer                       *m_slot_sizer { nullptr };
    std::vector<wxBitmapButton *>     m_slot_buttons;
    size_t                            m_last_slot { 0 };
    bool                              m_updating { false };
};

} // namespace GUI
} // namespace Slic3r

