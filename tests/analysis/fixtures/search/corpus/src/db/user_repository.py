class UserRepository:
    def find_by_email(self, email):
        return email

    def save(self, user):
        return user

    def delete_user(self, user_id):
        return user_id


def connect_database(url):
    """Opens a connection pool to the database."""
    return url
