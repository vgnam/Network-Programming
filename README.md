# FSMP/4.1 – Chia sẻ file theo nhóm (bản tiến độ)

Bản này **chưa đủ 27 lệnh**: mỗi thành viên mới xong khoảng 60% phần việc của mình.
Đã xong gì, còn thiếu gì: xem thư mục [`progress/`](progress/).

## Build và chạy (Ubuntu 20.04, GCC)

```
make
./server 5500
./client 127.0.0.1 5500      (ở terminal khác)
```

Tài khoản mẫu: `tungbt`, `admin` (mật khẩu `123456`); `ductq` bị vô hiệu hóa.

Server hiện phục vụ **một client một lúc**. Client thứ hai phải chờ client thứ nhất thoát.

## Các nhánh

| Nhánh | Nội dung |
|---|---|
| `hai-anh` | phần nền: socket, đọc dòng lệnh, tài khoản, tạo nhóm |
| `quang-anh` | `hai-anh` + các lệnh nhóm |
| `nam` | `hai-anh` + file, thư mục, log |
