# Tiến độ: Vũ Gia Nam – khoảng 7/10 điểm

| Nhiệm vụ | Điểm | Trạng thái |
|---|---|---|
| Upload/Download file (STOR, RETR) | 2 | Xong, tối đa 10 MB |
| Thao tác với file: sửa tên, xóa, copy, di chuyển (RENAME, DELE, COPY, MOVE) | 2 | Xong |
| Thao tác với thư mục: tạo (MKD), sửa tên (RENAME), di chuyển (MOVE) | khoảng 1,8 trong 3 | Xong |
| Thao tác với thư mục: xóa (RMD), copy | khoảng 1,2 trong 3 | **Chưa** |
| Xử lý file có kích thước lớn bất kỳ | 2 | **Chưa** |
| Ghi log hoạt động (`server.log`, mật khẩu được che) | 1 | Xong |

## Còn phải làm

- **File lớn:** hiện đọc cả file vào RAM nên giới hạn 10 MB, lớn hơn thì trả 480.
  Cần truyền theo khối và ghi ra file tạm.
- **Thư mục:** RMD chưa có. COPY gặp thư mục thì tạm trả 574. Cần duyệt đệ quy cây thư mục.

## Phụ thuộc phần của người khác

- **Chưa kiểm tra quyền người gọi** (515/535): ai đăng nhập rồi cũng thao tác được file của
  mọi nhóm. Hàm `require_group` của Hải Anh đã có, nhưng chưa được gọi trong các lệnh file.
- Mã 443/444 (đang bận) chưa cần, vì server mới phục vụ một client một lúc.

## Code ở đâu

`TCP_Server/file.c`, `write_log` và `remember_request` trong `TCP_Server/server.c`,
`upload` và `download` trong `TCP_Client/client.c`.
