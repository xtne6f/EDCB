using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;

namespace EpgTimer
{
    /// <summary>
    /// AddReserveEpgWindow.xaml の相互作用ロジック
    /// </summary>
    public partial class AddReserveEpgWindow : Window
    {
        private EpgEventInfo eventInfo = null;
        private int pendingMode = 0;

        public AddReserveEpgWindow()
        {
            InitializeComponent();
        }

        public void SetOpenMode(int mode)
        {
            if (pendingMode >= 0)
            {
                pendingMode = mode == 0 && tabItem_reserve.IsEnabled ? 0 : 1;
            }
            else
            {
                tabControl.SelectedIndex = mode == 0 && tabItem_reserve.IsEnabled ? 0 : 1;
            }
        }

        public int GetOpenMode()
        {
            return pendingMode >= 0 ? pendingMode : tabControl.SelectedIndex == 0 ? 0 : 1;
        }

        public void SetReservable(bool reservable)
        {
            tabItem_reserve.IsEnabled = reservable;
            button_add_reserve.IsEnabled = reservable;
            SetOpenMode(GetOpenMode());
        }

        public void SetEventInfo(EpgEventInfo eventData)
        {
            eventInfo = eventData;
            textBox_info.Text = CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.BasicInfo);
            richTextBox_descInfo.Document = new FlowDocument(CommonManager.ConvertDisplayText(
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.BasicText),
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.ExtendedText),
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.PropertyInfo)));
#if NETCOREAPP
#pragma warning disable WPF0001
            // (おそらくバグにより)フォントが継承されないため
            if (Application.Current.ThemeMode != ThemeMode.None)
            {
                richTextBox_descInfo.Document.FontFamily = richTextBox_descInfo.FontFamily;
                richTextBox_descInfo.Document.FontSize = richTextBox_descInfo.FontSize;
            }
#pragma warning restore WPF0001
#endif
        }

        private void Window_Loaded(object sender, RoutedEventArgs e)
        {
            // 初期ウィンドウ高さをモード0タブの高さに適応させるため
            if (SizeToContent != SizeToContent.Manual)
            {
                Height = ActualHeight;
                SizeToContent = SizeToContent.Manual;
            }
            if (pendingMode >= 0)
            {
                int mode = pendingMode;
                pendingMode = -1;
                SetOpenMode(mode);
            }
            if (tabControl.SelectedItem != null)
            {
                ((TabItem)tabControl.SelectedItem).Focus();
            }
        }

        private void button_add_reserve_Click(object sender, RoutedEventArgs e)
        {
            try
            {
                if (eventInfo.StartTimeFlag == 0)
                {
                    MessageBox.Show("開始時間未定のため予約できません");
                    return;
                }

                ReserveData reserveInfo = new ReserveData();
                if (eventInfo.ShortInfo != null)
                {
                    reserveInfo.Title = eventInfo.ShortInfo.event_name;
                }

                reserveInfo.StartTime = eventInfo.start_time;
                reserveInfo.StartTimeEpg = eventInfo.start_time;

                if (eventInfo.DurationFlag == 0)
                {
                    reserveInfo.DurationSecond = 10 * 60;
                }
                else
                {
                    reserveInfo.DurationSecond = eventInfo.durationSec;
                }

                ulong key = CommonManager.Create64Key(eventInfo.original_network_id, eventInfo.transport_stream_id, eventInfo.service_id);
                if (ChSet5.Instance.ChList.ContainsKey(key) == true)
                {
                    reserveInfo.StationName = ChSet5.Instance.ChList[key].ServiceName;
                }
                reserveInfo.OriginalNetworkID = eventInfo.original_network_id;
                reserveInfo.TransportStreamID = eventInfo.transport_stream_id;
                reserveInfo.ServiceID = eventInfo.service_id;
                reserveInfo.EventID = eventInfo.event_id;
                reserveInfo.RecSetting = recSettingView.GetRecSetting();

                List<ReserveData> list = new List<ReserveData>();
                list.Add(reserveInfo);
                ErrCode err = CommonManager.CreateSrvCtrl().SendAddReserve(list);
                if (err != ErrCode.CMD_SUCCESS)
                {
                    MessageBox.Show(CommonManager.GetErrCodeText(err) ?? "予約登録でエラーが発生しました。終了時間がすでに過ぎている可能性があります。");
                }
            }
            catch (Exception ex)
            {
                MessageBox.Show(ex.ToString());
            }
            Close();
        }

        private void button_save_program_Click(object sender, RoutedEventArgs e)
        {
            CommonManager.Instance.ShowSaveProgramTextDialog(
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.BasicInfoForProgramText) +
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.BasicTextForProgramText) +
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.ExtendedTextForProgramText) +
                CommonManager.ConvertProgramText(eventInfo, EventInfoTextMode.PropertyInfo));
        }

        private void Window_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (Keyboard.Modifiers == ModifierKeys.Control)
            {
                switch (e.Key)
                {
                    case Key.S:
                        if (button_add_reserve.IsEnabled)
                        {
                            // バインディング更新のためフォーカスを移す
                            button_add_reserve.Focus();
                            button_add_reserve.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                        }
                        e.Handled = true;
                        break;
                }
            }
            else if (Keyboard.Modifiers == ModifierKeys.None)
            {
                switch (e.Key)
                {
                    case Key.Escape:
                        Close();
                        e.Handled = true;
                        break;
                }
            }
        }

        private void button_cancel_Click(object sender, RoutedEventArgs e)
        {
            Close();
        }
    }
}
