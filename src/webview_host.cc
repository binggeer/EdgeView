#include "webview_host.h"

#include <tuple>

#include "edgeview_data.h"

static bool class_registered = false;

static const wchar_t kEdgeViewWidgetClassName[] = L"EdgeView_WidgetWin_0";

static void SetUserDataPtr(HWND hWnd, void* ptr) {
  SetLastError(ERROR_SUCCESS);
  std::ignore =
      ::SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ptr));
}

// Forward declaration (in namespace) so EnableDragAnywhere can reference the proc.
namespace edgeview { static LRESULT CALLBACK WebViewChildProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam); }

template <typename T>
static T GetUserDataPtr(HWND hWnd) {
  return reinterpret_cast<T>(GetWindowLongPtr(hWnd, GWLP_USERDATA));
}

namespace edgeview {

EdgeWidgetHost::EdgeWidgetHost(base::WeakPtr<BrowserData> parent, HWND hParent,
                               RECT rtRect)
    : webview(parent) {
  RegisterWidgetClass();

  const DWORD dwStyle = hParent ? WS_CHILD | WS_VISIBLE : WS_POPUP | WS_VISIBLE;
  base_window = CreateWindowExW(WS_EX_TRANSPARENT, kEdgeViewWidgetClassName,
                                kEdgeViewWidgetClassName, dwStyle, rtRect.left,
                                rtRect.top, rtRect.right, rtRect.bottom,
                                hParent, nullptr, GetModuleHandle(0), this);
}

EdgeWidgetHost::~EdgeWidgetHost() {
  if (base_window) {
    HWND webview2_widget = ::GetWindow(base_window, GW_CHILD);
    HWND chrome_widget = webview2_widget ? ::GetWindow(webview2_widget, GW_CHILD) : nullptr;
    HWND target = chrome_widget ? chrome_widget : (webview2_widget ? webview2_widget : base_window);

    if (target) {
      // Remove owner prop
      RemoveProp(target, L"EdgeView_SubclassOwner");

      // Restore previous proc stored in prop if present
      WNDPROC prev = reinterpret_cast<WNDPROC>(GetProp(target, L"EdgeView_SubclassPrevProc"));
      if (prev) {
        SetWindowLongPtr(target, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prev));
        RemoveProp(target, L"EdgeView_SubclassPrevProc");
      } else if (child_prev_proc_) {
        SetWindowLongPtr(target, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(child_prev_proc_));
        child_prev_proc_ = nullptr;
      }
    }

    SetUserDataPtr(base_window, nullptr);
    DestroyWindow(base_window);
  }
}

void EdgeWidgetHost::OnSize() {
  if (webview->core_controller) {
    RECT rt;
    ::GetClientRect(base_window, &rt);
    webview->core_controller->put_Bounds(rt);
  }
}

void EdgeWidgetHost::OnFocus() {
  if (webview->core_controller) {
    HWND chrome_widget =
        ::GetWindow(::GetWindow(base_window, GW_CHILD), GW_CHILD);
    ::SetFocus(chrome_widget);
  }
}

void EdgeWidgetHost::EnableDragAnywhere() {
  if (!base_window) return;

  // Find the deepest child that likely receives mouse input
  HWND wrapper_widget = base_window;
  HWND webview2_widget = ::GetWindow(wrapper_widget, GW_CHILD);
  HWND chrome_widget = webview2_widget ? ::GetWindow(webview2_widget, GW_CHILD) : nullptr;
  HWND target = chrome_widget ? chrome_widget : (webview2_widget ? webview2_widget : wrapper_widget);

  if (!target) return;

  // Store pointer to this instance on the child window so the proc can access it
  SetProp(target, L"EdgeView_SubclassOwner", reinterpret_cast<HANDLE>(this));

  // Subclass the child window and keep the previous proc
  child_prev_proc_ = reinterpret_cast<WNDPROC>(
      SetWindowLongPtr(target, GWLP_WNDPROC,
                       reinterpret_cast<LONG_PTR>(WebViewChildProc)));

  // Also store previous proc in window property so the static proc can call it
  SetProp(target, L"EdgeView_SubclassPrevProc",
          reinterpret_cast<HANDLE>(child_prev_proc_));
}

void EdgeWidgetHost::RegisterWidgetClass() {
  // Only register the class one time.
  if (class_registered) return;
  class_registered = true;

  WNDCLASSEX wcex = {0};

  wcex.cbSize = sizeof(WNDCLASSEX);
  wcex.lpszClassName = kEdgeViewWidgetClassName;
  wcex.lpfnWndProc = MainWndProc;
  wcex.hInstance = GetModuleHandle(0);
  wcex.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

  RegisterClassEx(&wcex);
}

LRESULT EdgeWidgetHost::MainWndProc(HWND hWnd, UINT message, WPARAM wParam,
                                    LPARAM lParam) {
  EdgeWidgetHost* self = nullptr;
  self = GetUserDataPtr<EdgeWidgetHost*>(hWnd);

  // Callback for the main window
  switch (message) {
    case WM_NCCREATE: {
      SetLayeredWindowAttributes(hWnd, 0, 0, LWA_ALPHA);
      CREATESTRUCT* cs = reinterpret_cast<CREATESTRUCT*>(lParam);
      self = reinterpret_cast<EdgeWidgetHost*>(cs->lpCreateParams);
      SetUserDataPtr(hWnd, self);
      break;
    }
    case WM_SIZE: {
      if (self) self->OnSize();
      break;
    }
    case WM_SETFOCUS: {
      if (self) self->OnFocus();
      break;
    }
    default:
      break;
  }

  return DefWindowProc(hWnd, message, wParam, lParam);
}

// Subclass procedure for the inner webview child window to forward
// left-button down to the parent as a caption drag (WM_NCLBUTTONDOWN).
static LRESULT CALLBACK WebViewChildProc(HWND hWnd, UINT message, WPARAM wParam,
                                         LPARAM lParam) {
  // Retrieve owner pointer stored as a prop on the child window
  EdgeWidgetHost* self =
      reinterpret_cast<EdgeWidgetHost*>(GetProp(hWnd, L"EdgeView_SubclassOwner"));

  if (self) {
    if (message == WM_LBUTTONDOWN) {
      // Initiate a window move by sending WM_NCLBUTTONDOWN with HTCAPTION
      ::ReleaseCapture();
      ::SendMessage(self->GetHandle(), WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }

    // Retrieve previous wndproc from window property and call it if present
    WNDPROC prev = reinterpret_cast<WNDPROC>(GetProp(hWnd, L"EdgeView_SubclassPrevProc"));
    if (prev)
      return CallWindowProc(prev, hWnd, message, wParam, lParam);
  }

  return DefWindowProc(hWnd, message, wParam, lParam);
}

}  // namespace edgeview
