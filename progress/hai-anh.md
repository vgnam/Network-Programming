# Tiến độ: Phạm Hải Anh – 7/10 điểm

| Nhiệm vụ | Điểm | Trạng thái |
|---|---|---|
| Xử lý truyền dòng (CRLF, dòng bị cắt, nhiều dòng liền nhau, mã 505) | 1 | Xong |
| Đăng ký và quản lý tài khoản (REG, PASSWD, `account.txt`) | 2 | Xong |
| Đăng nhập và quản lý phiên (LOGIN, QUIT, khóa sau 5 lần sai) | 2 | Xong, trừ mã 529 (xem dưới) |
| Tạo nhóm chia sẻ (MKGRP, `group.txt`) | 1 | Xong |
| Cơ chế vào/ra socket trên server | 2 | **Chưa** |
| Kiểm soát quyền truy cập: lệnh nhóm (`require_group`: 512, 515, 535) | 1 trong 2 | Xong, nhánh `quang-anh` đang dùng |
| Kiểm soát quyền truy cập: lệnh file | 1 trong 2 | **Chưa** |

## Còn phải làm

- **Vào/ra socket:** đang tạm dùng socket blocking, một client một lúc. Cần chuyển sang
  non-blocking + `poll()`, thêm mã 469 (server đầy), 499 (timeout).
  Mã 529 (tài khoản đang online nơi khác) chỉ có ý nghĩa sau bước này.
- **Kiểm soát quyền cho lệnh file:** gọi `require_group` trong các lệnh file của Nam
  (tạo thư mục, upload, download: thành viên; xóa, sửa tên, copy, di chuyển: trưởng nhóm).

## Code ở đâu

`TCP_Server/server.c`, `TCP_Server/account.c`, `cmd_mkgrp` và `require_group` trong `TCP_Server/group.c`.
