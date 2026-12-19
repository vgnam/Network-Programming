# FSMP/4.2 – Chia sẻ file theo nhóm

Cài đặt đơn giản theo đặc tả FSMP/4.2: đủ 27 lệnh, server một tiến trình dùng `poll()` và socket non-blocking.

## Build và chạy (Ubuntu 20.04, GCC)

```
make
./server 5500
./client 127.0.0.1 5500      (ở terminal khác)
```

Server đọc và ghi trong thư mục đang đứng:

| File / thư mục | Nội dung |
|---|---|
| `account.txt` | `username password` |
| `group.txt` | nhóm, thành viên, yêu cầu và lời mời (tự tạo) |
| `storage/<gid>/` | file của từng nhóm (tự tạo) |
| `server.log` | `[dd/mm/yyyy hh:mm:ss]$IP:Port$user$request$code`, mật khẩu được che; sự kiện có tên `EV_...` |

Tài khoản mẫu: `tungbt`, `admin`, `ductq` (mật khẩu `123456`).

## Cấu trúc mã

| File | Nội dung | Phân công trong đặc tả |
|---|---|---|
| `TCP_Server/server.c` | socket, `poll()`, line/raw mode, phân tích lệnh, reply, log, timeout | Hải Anh (truyền dòng, I/O); Gia Nam (log) |
| `TCP_Server/account.c` | REG, LOGIN, PASSWD, QUIT, khóa đăng nhập | Hải Anh |
| `TCP_Server/group.c` | 14 lệnh nhóm và kiểm tra quyền | Quang Anh; Hải Anh (MKGRP, quyền) |
| `TCP_Server/file.c` | LIST, MKD, RMD, DELE, RENAME, MOVE, COPY, STOR, RETR | Gia Nam; Quang Anh (LIST) |
| `TCP_Client/client.c` | client dạng menu | |

## Kiến thức lấy từ homework

| Homework | Dùng ở đâu |
|---|---|
| HW3 (UDP resolver) | tách module `.c` / `.h`, log có timestamp |
| HW4 (truyền file) | `send_all`, `read_line`, truyền file theo khối, định dạng log |
| HW5 (multi-process) | `fork()` cho COPY/RMD để không chặn event loop; `account.txt` |
| HW6 (multi-thread) | một tài khoản chỉ online trên một kết nối |
| HW7 (`poll()`) | vòng lặp `poll()`, danh sách session, xử lý stream theo `\r\n`, menu client |

## Những chỗ đặc tả không nói rõ và cách đã chọn

- Các hằng số ở Mục 0 nằm đầu `TCP_Server/server.h`. Ba hằng số đổi được lúc build để thử:
  `-DIDLE_TIMEOUT=...`, `-DTRANSFER_TIMEOUT=...`, `-DMAX_CLIENTS=...`.
- Bộ đếm khóa đăng nhập nằm trong RAM (restart server thì về 0).
- 150 không ghi log riêng vì mỗi lệnh chỉ có một dòng log, ghi lúc có 226 hoặc 480.
- File tạm của STOR nằm ở `storage/tmp/` (ngoài thư mục nhóm), commit bằng `link()` nên không ghi đè.
- Mật khẩu lưu dạng chữ thường trong `account.txt` (đặc tả không yêu cầu băm).
