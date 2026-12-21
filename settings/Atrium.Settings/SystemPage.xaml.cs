using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;

namespace Atrium.Settings;

/// <summary>Language, Windows startup, and shell integration controls.</summary>
public sealed partial class SystemPage : UserControl
{
    private Func<BarSettings>? _settings;
    private Func<bool>? _isLoading;
    private Action? _onChanged;
    private bool _populating;
    private readonly List<string> _backdropExcluded = [];
    private bool _rebuildingBackdrop;

    public SystemPage()
    {
        InitializeComponent();
    }

    internal event RoutedEventHandler? AdminActionClicked;

    internal void UpdateAdminCard(AdminCardState model)
    {
        AdminStatusText.Text = model.Status;
        AdminNoteText.Text = model.Note;
        AdminActionButton.Visibility = model.ButtonVisible ? Visibility.Visible : Visibility.Collapsed;
        AdminActionButton.Content = model.ButtonText ?? string.Empty;
        AdminActionButton.IsEnabled = model.ButtonEnabled;
    }

    internal void Bind(Func<BarSettings> settings, Func<bool> isLoading, Action onChanged)
    {
        _settings = settings;
        _isLoading = isLoading;
        _onChanged = onChanged;
        PopulateLanguagePicker();
        StartupSwitch.IsEnabled = !CoreClient.Development;
        StartupMethodPicker.IsEnabled = !CoreClient.Development;
        if (CoreClient.Development)
        {
            string tip = Loc.T("Development builds do not change Windows startup.");
            ToolTipService.SetToolTip(StartupSwitch, tip);
            ToolTipService.SetToolTip(StartupMethodPicker, tip);
        }
    }

    internal void Load(BarSettings s)
    {
        HideTaskbarSwitch.IsOn = s.HideTaskbar;
        KeepTaskbarWindowSwitch.IsOn = s.HideTaskbarKeepWindow;
        PeekSwitch.IsOn = s.WindowPeek;
        HideBannersSwitch.IsOn = s.HideBanners;
        WinKeySwitch.IsOn = s.WinKeyStart;
        WinNumbersSwitch.IsOn = s.WinNumbers;
        WinKeySearchSwitch.IsOn = s.WinKeySearch;
        WinKeyControlCenterSwitch.IsOn = s.WinKeyControlCenter;
        WinKeyQuickLinksSwitch.IsOn = s.WinKeyQuickLinks;
        WinKeyTaskViewSwitch.IsOn = s.WinKeyTaskView;
        _populating = true;
        WindowBackdropPicker.SelectedIndex = s.WindowBackdrop == "off" ? 0 : s.WindowBackdrop == "mica" ? 2 : 1;
        _populating = false;
        RebuildBackdropExcluded(s.WindowBackdropExcluded);
        (s.RemoteVisible ? RemoteAlways : s.RemoteAuto ? RemoteAuto : RemoteOff).IsChecked = true;
        RefreshRemoteNote(s.TrayHost);
        PauseDuringGamesSwitch.IsOn = s.PauseDuringGames;
        RememberGamesSwitch.IsOn = s.RememberGames;
        StartupSwitch.IsOn = s.StartOnLogin;
        UpdateStartupMethodState(s);

        string currentLanguage = s.Language == "zh" ? "zh-Hans" : s.Language;
        LanguagePicker.SelectedIndex = 0;
        for (int i = 0; i < LanguagePicker.Items.Count; i++)
        {
            if (LanguagePicker.Items[i] is ComboBoxItem item && (item.Tag as string) == currentLanguage)
                LanguagePicker.SelectedIndex = i;
        }
    }

    private void UpdateStartupMethodState(BarSettings s)
    {
        string mode = s.StartupMode == "task" ? "task" : "run";
        StartupMethodPicker.SelectedIndex = mode == "task" ? 1 : 0;
        StartupMethodPicker.IsEnabled = !CoreClient.Development && s.StartOnLogin;
    }

    // The picker follows locales/manifest.json: adding a language file and a
    // manifest entry is enough; no code change here.
    private void PopulateLanguagePicker()
    {
        _populating = true;
        LanguagePicker.Items.Clear();
        LanguagePicker.Items.Add(new ComboBoxItem { Content = Loc.T("Follow system"), Tag = "auto" });
        foreach (var (tag, name) in Loc.Languages)
            LanguagePicker.Items.Add(new ComboBoxItem { Content = name, Tag = tag });
        _populating = false;
    }

    private void Apply(Action<BarSettings> update)
    {
        if (_populating || _isLoading?.Invoke() != false || _settings == null) return;
        update(_settings());
        _onChanged?.Invoke();
    }

    private void OnLanguageChanged(object sender, SelectionChangedEventArgs e) =>
        Apply(s => s.Language = (LanguagePicker.SelectedItem as ComboBoxItem)?.Tag as string ?? "auto");

    private void OnStartupToggled(object sender, RoutedEventArgs e)
    {
        Apply(s =>
        {
            s.StartOnLogin = StartupSwitch.IsOn;
            StartupMethodPicker.IsEnabled = !CoreClient.Development && s.StartOnLogin;
        });
    }

    private void OnStartupMethodChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_populating || _isLoading?.Invoke() != false || _settings == null) return;
        if (StartupMethodPicker.SelectedItem is not ComboBoxItem { Tag: string raw }) return;
        string mode = raw == "task" ? "task" : "run";
        if (string.Equals(_settings().StartupMode, mode, StringComparison.Ordinal)) return;
        Apply(s => s.StartupMode = mode);
    }

    private void OnHideTaskbarToggled(object sender, RoutedEventArgs e) => Apply(s => s.HideTaskbar = HideTaskbarSwitch.IsOn);
    private void OnKeepTaskbarWindowToggled(object sender, RoutedEventArgs e) => Apply(s => s.HideTaskbarKeepWindow = KeepTaskbarWindowSwitch.IsOn);
    private void OnPeekToggled(object sender, RoutedEventArgs e) => Apply(s => s.WindowPeek = PeekSwitch.IsOn);
    private void OnHideBannersToggled(object sender, RoutedEventArgs e) => Apply(s => s.HideBanners = HideBannersSwitch.IsOn);
    private void OnWinKeyToggled(object sender, RoutedEventArgs e) => Apply(s => s.WinKeyStart = WinKeySwitch.IsOn);
    private void OnWinNumbersToggled(object sender, RoutedEventArgs e) => Apply(s => s.WinNumbers = WinNumbersSwitch.IsOn);
    private void OnWinKeySearchToggled(object sender, RoutedEventArgs e) => Apply(s => s.WinKeySearch = WinKeySearchSwitch.IsOn);
    private void OnWinKeyControlCenterToggled(object sender, RoutedEventArgs e) => Apply(s => s.WinKeyControlCenter = WinKeyControlCenterSwitch.IsOn);
    private void OnWinKeyQuickLinksToggled(object sender, RoutedEventArgs e) => Apply(s => s.WinKeyQuickLinks = WinKeyQuickLinksSwitch.IsOn);
    private void OnWinKeyTaskViewToggled(object sender, RoutedEventArgs e) => Apply(s => s.WinKeyTaskView = WinKeyTaskViewSwitch.IsOn);

    private void OnWindowBackdropChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_populating || _isLoading?.Invoke() != false || _settings == null) return;
        if (WindowBackdropPicker.SelectedItem is not ComboBoxItem { Tag: string mode }) return;
        if (string.Equals(_settings().WindowBackdrop, mode, StringComparison.Ordinal)) return;
        Apply(s => s.WindowBackdrop = mode);
    }

    // The excluded programs stay in the order the user typed them; each row edits its entry
    // in place, and the settings hold only trimmed, non-empty names.
    private void RebuildBackdropExcluded(IReadOnlyList<string> entries)
    {
        var cleaned = entries.Select(item => item.Trim()).Where(item => item.Length > 0).Take(64).ToList();
        _rebuildingBackdrop = true;
        _backdropExcluded.Clear();
        _backdropExcluded.AddRange(cleaned);
        BackdropExcludedList.Children.Clear();
        for (int i = 0; i < _backdropExcluded.Count; i++)
            BackdropExcludedList.Children.Add(BuildBackdropExcludedRow(i, _backdropExcluded[i]));
        _rebuildingBackdrop = false;
        AddBackdropExcludedButton.IsEnabled = _backdropExcluded.Count < 64;
    }

    private Grid BuildBackdropExcludedRow(int index, string entry)
    {
        var row = new Grid { ColumnSpacing = 8 };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var box = new TextBox { Text = entry, Tag = index, PlaceholderText = Loc.T("Program name, e.g. chrome.exe") };
        AutomationProperties.SetName(box, Loc.T("Program name"));
        box.TextChanged += OnBackdropExcludedTextChanged;
        var remove = new Button { Content = Loc.T("Remove"), Tag = index };
        remove.Click += OnRemoveBackdropExcluded;
        Grid.SetColumn(remove, 1);
        row.Children.Add(box);
        row.Children.Add(remove);
        return row;
    }

    private void ApplyBackdropExcluded()
    {
        var entries = _backdropExcluded
            .Select(item => item.Trim())
            .Where(item => item.Length > 0)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .Take(64)
            .ToList();
        Apply(s => s.WindowBackdropExcluded = [.. entries]);
    }

    private void OnBackdropExcludedTextChanged(object sender, TextChangedEventArgs e)
    {
        if (_rebuildingBackdrop || _isLoading?.Invoke() != false || _settings == null) return;
        if (sender is not TextBox { Tag: int index } box || index < 0 || index >= _backdropExcluded.Count) return;
        _backdropExcluded[index] = box.Text.Trim();
        ApplyBackdropExcluded();
    }

    private void OnAddBackdropExcluded(object sender, RoutedEventArgs e)
    {
        if (_settings == null) return;
        string entry = BackdropExcludedBox.Text.Trim();
        if (entry.Length == 0 || _backdropExcluded.Count >= 64 ||
            _backdropExcluded.Any(item => string.Equals(item, entry, StringComparison.OrdinalIgnoreCase)))
        {
            return;
        }
        BackdropExcludedBox.Text = string.Empty;
        _backdropExcluded.Add(entry);
        RebuildBackdropExcluded(_backdropExcluded);
        ApplyBackdropExcluded();
    }

    private void OnRemoveBackdropExcluded(object sender, RoutedEventArgs e)
    {
        if (sender is not FrameworkElement { Tag: int index } || index < 0 || index >= _backdropExcluded.Count) return;
        _backdropExcluded.RemoveAt(index);
        RebuildBackdropExcluded(_backdropExcluded);
        ApplyBackdropExcluded();
    }
    private void OnModeRowSizeChanged(object sender, SizeChangedEventArgs e)
    {
        bool stacked = e.NewSize.Width < 440;
        Grid.SetColumn(RemoteMode, stacked ? 0 : 1);
        Grid.SetRow(RemoteMode, stacked ? 1 : 0);
        RemoteMode.HorizontalAlignment = stacked ? HorizontalAlignment.Left : HorizontalAlignment.Right;
        RemoteMode.Margin = new Thickness(0, stacked ? 10 : 0, 0, 0);
    }

    internal void RefreshRemoteNote(bool trayHost)
    {
        RemoteNote.Text = RemoteAlways.IsChecked == true
            ? Loc.T("Keep Atrium Glass visible during remote access, recording and screen sharing.")
            : RemoteAuto.IsChecked != true ? Loc.T("Some remote apps may miss the taskbar.")
            : trayHost ? Loc.T("Detect RustDesk and UU Remote. Keep the RustDesk tray icon visible.")
            : Loc.T("Detects UU Remote only. To detect RustDesk too, enable Host tray icons and show the RustDesk tray icon.");
    }

    private void OnRemoteModeChanged(object sender, RoutedEventArgs e)
    {
        Apply(s =>
        {
            s.RemoteVisible = RemoteAlways.IsChecked == true;
            s.RemoteAuto = RemoteAuto.IsChecked == true;
            RefreshRemoteNote(s.TrayHost);
        });
    }
    private void OnPauseDuringGamesToggled(object sender, RoutedEventArgs e) => Apply(s => s.PauseDuringGames = PauseDuringGamesSwitch.IsOn);
    private void OnRememberGamesToggled(object sender, RoutedEventArgs e) => Apply(s => s.RememberGames = RememberGamesSwitch.IsOn);
    private void OnAdminActionClicked(object sender, RoutedEventArgs e) => AdminActionClicked?.Invoke(sender, e);
}
